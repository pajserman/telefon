"""Telefon desktop window; run with Python 3.12 on Windows x64."""

from collections.abc import Callable
import http.client
import queue
import threading
import tkinter as tk
from tkinter import messagebox, ttk

try:
    import pjsua2 as pj
except ImportError as error:
    raise SystemExit(
        "PJSIP could not be loaded. Use 64-bit Python 3.12 and install requirements.txt.\n"
        "See python_client/README.md. Details: " + str(error)
    ) from error

from engine import Phone, fetch_phonebook


class Telefon:
    def __init__(self, root: tk.Tk) -> None:
        self.root = root
        self.phone = Phone(self.event)
        self.closing = False
        self.generation = 0
        self.fetching = False
        self.directory_results: queue.SimpleQueue[
            tuple[int, list[tuple[str, str]] | None, str]
        ] = queue.SimpleQueue()
        self.server = tk.StringVar()
        self.number = tk.StringVar()
        self.password = tk.StringVar()
        self.destination = tk.StringVar()
        self.registration = tk.StringVar(value="Disconnected")
        self.call_status = tk.StringVar(value="No active call")
        self.directory_status = tk.StringVar(value="Connect to load the phonebook")
        self.error = tk.StringVar()

        root.title("Telefon")
        root.geometry("740x700")
        root.minsize(620, 650)
        root.protocol("WM_DELETE_WINDOW", self.quit)
        style = ttk.Style(root)
        if "vista" in style.theme_names():
            style.theme_use("vista")
        style.configure("Title.TLabel", font=("Segoe UI", 22, "bold"))
        style.configure("Status.TLabel", font=("Segoe UI", 11, "bold"))
        style.configure("Error.TLabel", foreground="#a21d27")
        style.configure("Treeview", rowheight=28)
        body = ttk.Frame(root, padding=22)
        body.grid(sticky="nsew")
        root.rowconfigure(0, weight=1)
        root.columnconfigure(0, weight=1)
        body.columnconfigure(0, weight=1)
        body.rowconfigure(4, weight=1)
        ttk.Label(body, text="Telefon", style="Title.TLabel").grid(sticky="w")
        ttk.Label(body, text="Your LAN telephone").grid(sticky="w", pady=(0, 14))

        login = ttk.LabelFrame(body, text="Account", padding=12)
        login.grid(row=2, sticky="ew")
        login.columnconfigure(0, weight=2)
        login.columnconfigure(1, weight=1)
        login.columnconfigure(2, weight=2)
        self.login_fields = []
        for column, (label, variable) in enumerate((
            ("Server IP / hostname", self.server),
            ("Your number", self.number),
            ("Password", self.password),
        )):
            ttk.Label(login, text=label).grid(row=0, column=column, sticky="w")
            entry = ttk.Entry(login, textvariable=variable, width=16,
                              show="*" if variable is self.password else "")
            entry.grid(row=1, column=column, sticky="ew", padx=(0, 8), pady=(4, 10))
            self.login_fields.append(entry)
        session_buttons = ttk.Frame(login)
        session_buttons.grid(row=2, column=0, sticky="w")
        self.connect_button = ttk.Button(session_buttons, text="Connect", command=self.connect)
        self.connect_button.grid(row=0, column=0, padx=(0, 6))
        self.disconnect_button = ttk.Button(session_buttons, text="Disconnect", command=self.disconnect)
        self.disconnect_button.grid(row=0, column=1, padx=(0, 8))
        ttk.Label(login, textvariable=self.registration, wraplength=340).grid(
            row=2, column=1, columnspan=2, sticky="w"
        )

        controls = ttk.LabelFrame(body, text="Call", padding=12)
        controls.grid(row=3, sticky="ew", pady=12)
        controls.columnconfigure(0, weight=1)
        ttk.Label(controls, text="Destination number").grid(sticky="w")
        destination = ttk.Entry(controls, textvariable=self.destination, width=12)
        destination.grid(row=1, column=0, sticky="ew", padx=(0, 8), pady=5)
        destination.bind("<Return>", lambda event: self.dial())
        self.call_button = ttk.Button(controls, text="Call", command=self.dial)
        self.call_button.grid(row=1, column=1)
        actions = ttk.Frame(controls)
        actions.grid(row=2, column=0, columnspan=2, sticky="w", pady=5)
        self.answer_button = ttk.Button(actions, text="Answer", command=lambda: self.run(self.phone.answer))
        self.answer_button.grid(row=0, column=0, padx=(0, 8))
        self.decline_button = ttk.Button(actions, text="Decline", command=lambda: self.run(self.phone.hangup))
        self.decline_button.grid(row=0, column=1, padx=(0, 8))
        self.hangup_button = ttk.Button(actions, text="Hang up", command=lambda: self.run(self.phone.hangup))
        self.hangup_button.grid(row=0, column=2)
        ttk.Label(controls, textvariable=self.call_status, style="Status.TLabel",
                  wraplength=600).grid(row=3, column=0, columnspan=2, sticky="w", pady=(6, 0))

        directory = ttk.LabelFrame(body, text="Phonebook", padding=12)
        directory.grid(row=4, sticky="nsew")
        directory.columnconfigure(0, weight=1)
        directory.rowconfigure(1, weight=1)
        self.refresh_button = ttk.Button(directory, text="Refresh", command=self.refresh)
        self.refresh_button.grid(row=0, column=1, sticky="e", pady=(0, 8))
        ttk.Label(directory, textvariable=self.directory_status, wraplength=480).grid(
            row=0, column=0, sticky="w", pady=(0, 8)
        )
        self.contacts = ttk.Treeview(directory, columns=("number", "name"), show="headings", height=5)
        self.contacts.heading("number", text="Number")
        self.contacts.heading("name", text="Name")
        self.contacts.column("number", width=95, stretch=False)
        self.contacts.column("name", width=350)
        self.contacts.grid(row=1, column=0, columnspan=2, sticky="nsew")
        scroll = ttk.Scrollbar(directory, orient="vertical", command=self.contacts.yview)
        scroll.grid(row=1, column=2, sticky="ns")
        self.contacts.configure(yscrollcommand=scroll.set)
        self.contacts.bind("<<TreeviewSelect>>", self.select_contact)
        self.contacts.bind("<Double-1>", lambda event: self.dial())
        self.contacts.bind("<Return>", lambda event: self.dial())
        ttk.Label(body, textvariable=self.error, style="Error.TLabel",
                  wraplength=660).grid(row=5, sticky="w", pady=(8, 0))
        ttk.Label(body, text="Trusted LAN only. Calls are not encrypted. Use a headset.").grid(
            row=6, sticky="w", pady=(8, 0)
        )
        self.update_buttons()
        self.login_fields[0].focus_set()
        root.after(20, self.poll)

    def run(self, action: Callable[[], None]) -> None:
        self.error.set("")
        try:
            action()
        except (ValueError, pj.Error) as error:
            self.error.set(error.reason if isinstance(error, pj.Error) else str(error))
        self.update_buttons()

    def connect(self) -> None:
        self.generation += 1
        self.run(lambda: self.phone.connect(
            self.server.get().strip(), self.number.get().strip(), self.password.get()
        ))
        if self.phone.endpoint is not None:
            self.password.set("")

    def disconnect(self) -> None:
        self.generation += 1
        self.fetching = False
        self.password.set("")
        self.run(self.phone.disconnect)

    def dial(self) -> None:
        self.run(lambda: self.phone.dial(self.destination.get().strip()))

    def event(self, kind: str, detail: str) -> None:
        if kind == "registration":
            was_registered = self.registration.get().startswith("Registered as ")
            self.registration.set(detail)
            if self.phone.registered and not was_registered and not self.phone.stopping:
                self.refresh()
        elif kind in ("incoming", "call", "ended"):
            self.call_status.set(detail)
            if kind == "incoming":
                self.root.bell()
                self.root.deiconify()
                self.root.lift()
        elif kind == "error":
            self.error.set(detail)
        elif kind == "closed":
            self.generation += 1
            self.fetching = False
            self.registration.set(detail)
            self.call_status.set("No active call")
            self.password.set("")
            self.clear_contacts()
            self.directory_status.set("Connect to load the phonebook")
        self.update_buttons()

    def update_buttons(self) -> None:
        connected = self.phone.endpoint is not None
        active = self.phone.call is not None
        incoming = active and self.phone.call.incoming and not self.phone.call.answered
        ready = self.phone.registered and not self.phone.stopping and not self.closing
        self.connect_button.configure(state="disabled" if connected or self.closing else "normal")
        self.disconnect_button.configure(
            state="normal" if connected and not self.phone.stopping and not self.closing else "disabled"
        )
        for field in self.login_fields:
            field.configure(state="disabled" if connected or self.closing else "normal")
        self.call_button.configure(state="normal" if ready and not active else "disabled")
        self.answer_button.configure(state="normal" if incoming and ready else "disabled")
        self.decline_button.configure(state="normal" if incoming and not self.phone.stopping else "disabled")
        self.hangup_button.configure(state="normal" if active and not self.phone.stopping else "disabled")
        self.refresh_button.configure(state="normal" if ready and not self.fetching else "disabled")

    def clear_contacts(self) -> None:
        for item in self.contacts.get_children():
            self.contacts.delete(item)

    def select_contact(self, event) -> None:
        selected = self.contacts.selection()
        if selected:
            self.destination.set(str(self.contacts.item(selected[0], "values")[0]))

    def refresh(self) -> None:
        if self.fetching or not self.phone.registered or self.phone.stopping:
            return
        self.fetching = True
        self.directory_status.set("Loading... (existing entries may be outdated)")
        generation, host = self.generation, self.phone.host

        def fetch() -> None:
            try:
                entries = fetch_phonebook(host)
            except (OSError, ValueError, http.client.HTTPException) as error:
                self.directory_results.put((generation, None, str(error)))
            else:
                self.directory_results.put((generation, entries, ""))

        threading.Thread(target=fetch, name="phonebook", daemon=True).start()
        self.update_buttons()

    def poll(self) -> None:
        try:
            self.phone.poll()
        except pj.Error as error:
            self.error.set(f"Phone engine: {error.reason}")
            self.phone.disconnect()
        while not self.directory_results.empty():
            generation, entries, error = self.directory_results.get()
            if generation != self.generation:
                continue
            self.fetching = False
            if error:
                self.directory_status.set("Unavailable; existing entries may be outdated. Refresh to retry.")
                self.error.set(f"Phonebook: {error}")
            elif entries is not None:
                self.clear_contacts()
                for number, name in entries:
                    self.contacts.insert("", "end", values=(number, name))
                self.directory_status.set(f"{len(entries)} phones. Select a contact or double-click to call.")
        self.update_buttons()
        if self.closing and self.phone.endpoint is None:
            self.root.destroy()
        else:
            self.root.after(20, self.poll)

    def quit(self) -> None:
        self.closing = True
        self.disconnect()
        self.update_buttons()


def main() -> None:
    root = tk.Tk()

    def report_error(exc, value, traceback) -> None:
        messagebox.showerror("Telefon error", str(value), parent=root)

    root.report_callback_exception = report_error
    Telefon(root)
    root.mainloop()


if __name__ == "__main__":
    main()
