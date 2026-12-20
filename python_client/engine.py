"""Single-call PJSIP adapter. All methods and callbacks run on the UI thread."""

from collections.abc import Callable
import re
import time
import unicodedata
from urllib.request import ProxyHandler, build_opener

import pjsua2 as pj


def validate_host(host: str) -> str:
    if len(host) > 253 or not all(
        re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?", label)
        for label in host.split(".")
    ):
        raise ValueError("Enter a server hostname or IPv4 address, without http:// or a port.")
    return host


def validate_number(number: str) -> str:
    if re.fullmatch(r"[0-9]{4}", number) is None:
        raise ValueError("Phone numbers must contain exactly four digits, including leading zeros.")
    return number


def audio_options() -> pj.CallOpParam:
    options = pj.CallOpParam(True)
    options.opt.audioCount = 1
    options.opt.videoCount = 0
    # PJSIP 2.17 also enables a real-time text stream by default.
    if hasattr(options.opt, "textCount"):
        options.opt.textCount = 0
    return options


def fetch_phonebook(host: str) -> list[tuple[str, str]]:
    validate_host(host)
    limit = 4 * 1024 * 1024
    # LAN requests must not send directory data through an environment HTTP proxy.
    with build_opener(ProxyHandler({})).open(
        f"http://{host}:8081/phonebook", timeout=5
    ) as response:
        if response.status != 200:
            raise ValueError(f"Phonebook returned HTTP {response.status}.")
        if (response.headers.get_content_type() != "text/tab-separated-values"
                or response.headers.get_content_charset() != "utf-8"):
            raise ValueError("Phonebook returned an unexpected content type.")
        expected = response.headers.get("Content-Length")
        if expected is None or not expected.isascii() or not expected.isdecimal():
            raise ValueError("Phonebook is missing a valid Content-Length.")
        if int(expected) > limit:
            raise ValueError("Phonebook exceeds the 4 MiB limit.")
        body = response.read(limit + 1)
        if len(body) != int(expected) or len(body) > limit:
            raise ValueError("Phonebook is truncated or oversized.")
    text = body.decode("utf-8")
    if text and not text.endswith("\n"):
        raise ValueError("Phonebook has an incomplete last entry.")
    entries = []
    seen = set()
    for line in text.split("\n")[:-1]:
        number, separator, name = line.partition("\t")
        validate_number(number)
        if (not separator or not name or number in seen
                or any(unicodedata.category(char).startswith("C") for char in name)):
            raise ValueError("Phonebook contains an invalid entry.")
        seen.add(number)
        entries.append((number, name))
    return entries


class Account(pj.Account):
    def __init__(self, phone: "Phone") -> None:
        super().__init__()
        self.phone = phone

    def onRegState(self, prm) -> None:
        try:
            info = self.getInfo()
            self.phone.registered = bool(info.regIsActive and 200 <= info.regStatus < 300)
            self.phone.emit(
                "registration",
                f"Registered as {self.phone.number}" if self.phone.registered
                else f"Not registered: {info.regStatus} {info.regStatusText}",
            )
        except pj.Error as error:
            self.phone.emit("error", f"Registration: {error.reason}")

    def onIncomingCall(self, prm) -> None:
        call = Call(self, prm.callId, incoming=True)
        if self.phone.call is not None or self.phone.stopping:
            self.phone.retired.append(call)
            try:
                options = pj.CallOpParam()
                options.statusCode = 486
                call.hangup(options)
            except pj.Error as error:
                self.phone.emit("error", f"Reject busy call: {error.reason}")
            return
        self.phone.call = call
        try:
            options = pj.CallOpParam()
            options.statusCode = 180
            call.answer(options)
            self.phone.emit("incoming", f"Incoming: {call.getInfo().remoteUri}")
        except pj.Error as error:
            self.phone.emit("error", f"Receive call: {error.reason}")
            self.phone.abort_call()


class Call(pj.Call):
    def __init__(self, account: Account, call_id: int = -1, incoming: bool = False) -> None:
        super().__init__(account, call_id)
        self.phone = account.phone
        self.incoming = incoming
        self.answered = False

    def onCallState(self, prm) -> None:
        try:
            info = self.getInfo()
            if self.phone.call is not self:
                return
            self.answered = info.state in (
                pj.PJSIP_INV_STATE_CONNECTING, pj.PJSIP_INV_STATE_CONFIRMED
            )
            if info.state == pj.PJSIP_INV_STATE_DISCONNECTED:
                self.phone.retired.append(self)
                self.phone.call = None
                self.phone.emit("ended", f"Call ended: {info.lastStatusCode} {info.lastReason}")
            else:
                self.phone.emit("call", f"{info.stateText}: {info.remoteUri}")
        except pj.Error as error:
            self.phone.emit("error", f"Call status: {error.reason}")

    def onCallMediaState(self, prm) -> None:
        if self.phone.call is not self or self.phone.stopping:
            return
        try:
            info = self.getInfo()
            for index, media in enumerate(info.media):
                if media.type == pj.PJMEDIA_TYPE_AUDIO and media.status == pj.PJSUA_CALL_MEDIA_ACTIVE:
                    audio = self.getAudioMedia(index)
                    devices = self.phone.endpoint.audDevManager()
                    audio.startTransmit(devices.getPlaybackDevMedia())
                    devices.getCaptureDevMedia().startTransmit(audio)
        except pj.Error as error:
            self.phone.emit("error", f"Microphone/speaker unavailable: {error.reason}")
            self.phone.abort_call()


class Phone:
    def __init__(self, emit: Callable[[str, str], None]) -> None:
        self.emit = emit
        self.endpoint: pj.Endpoint | None = None
        self.account: Account | None = None
        self.call: Call | None = None
        self.retired: list[Call] = []
        self.registered = False
        self.stopping = False
        self.deadline = 0.0
        self.host = ""
        self.number = ""

    def connect(self, host: str, number: str, password: str) -> None:
        if self.endpoint is not None:
            raise ValueError("Disconnect before starting another session.")
        self.host = validate_host(host)
        self.number = validate_number(number)
        if not password or any(char in password for char in "\r\n\0"):
            raise ValueError("Enter the account password without line breaks.")
        self.stopping = False
        self.emit("registration", "Connecting...")
        self.endpoint = pj.Endpoint()
        try:
            self.endpoint.libCreate()
            config = pj.EpConfig()
            config.uaConfig.threadCnt = 0
            config.uaConfig.mainThreadOnly = True
            config.uaConfig.maxCalls = 2  # A second INVITE can be explicitly rejected as busy.
            config.uaConfig.userAgent = "Telefon-Python"
            config.logConfig.level = 0
            config.logConfig.consoleLevel = 0
            config.medConfig.clockRate = 8000
            config.medConfig.sndClockRate = 0
            config.medConfig.channelCount = 1
            config.medConfig.audioFramePtime = 20
            config.medConfig.noVad = True
            self.endpoint.libInit(config)
            transport = pj.TransportConfig()
            transport.port = 0
            transport_id = self.endpoint.transportCreate(pj.PJSIP_TRANSPORT_UDP, transport)
            self.endpoint.libStart()
            for codec in self.endpoint.codecEnum2():
                self.endpoint.codecSetPriority(codec.codecId, 255 if codec.codecId == "PCMU/8000/1" else 0)
            account_config = pj.AccountConfig()
            account_config.idUri = f"sip:{number}@{host}"
            account_config.regConfig.registrarUri = f"sip:{host}:5060;transport=udp"
            account_config.regConfig.timeoutSec = 120
            account_config.regConfig.retryIntervalSec = 30
            account_config.regConfig.firstRetryIntervalSec = 2
            account_config.sipConfig.transportId = transport_id
            account_config.sipConfig.authCreds.append(
                pj.AuthCredInfo("digest", "*", number, 0, password)
            )
            account_config.mediaConfig.srtpUse = pj.PJMEDIA_SRTP_DISABLED
            account_config.mediaConfig.transportConfig.port = 0
            self.account = Account(self)
            self.account.create(account_config)
        except pj.Error:
            self.close()
            raise

    def poll(self) -> None:
        if self.endpoint is None:
            return
        self.endpoint.libHandleEvents(0)
        # SWIG callback objects must outlive the native callback stack.
        self.retired.clear()
        if self.stopping and (
            time.monotonic() >= self.deadline
            or (self.call is None and not self.registered)
        ):
            self.close()

    def dial(self, number: str) -> None:
        validate_number(number)
        if not self.registered or self.stopping or self.account is None:
            raise ValueError("Connect and wait for registration before calling.")
        if self.call is not None:
            raise ValueError("End the current call before starting another.")
        call = Call(self.account)
        self.call = call
        options = audio_options()
        try:
            call.makeCall(f"sip:{number}@{self.host}:5060;transport=udp", options)
        except pj.Error:
            if self.call is call:
                self.call = None
            self.retired.append(call)
            raise

    def answer(self) -> None:
        if self.call is None or not self.call.incoming or self.call.answered or self.stopping:
            raise ValueError("There is no incoming call to answer.")
        options = audio_options()
        options.statusCode = 200
        self.call.answer(options)

    def hangup(self) -> None:
        if self.call is None:
            raise ValueError("There is no call to end.")
        options = pj.CallOpParam()
        options.statusCode = 603 if self.call.incoming and not self.call.answered else 0
        # PJSIP selects CANCEL, a final rejection, or BYE from the dialog state.
        self.call.hangup(options)

    def abort_call(self) -> None:
        if self.call is not None:
            try:
                self.hangup()
            except pj.Error as error:
                self.emit("error", f"End failed call: {error.reason}")

    def disconnect(self) -> None:
        if self.endpoint is None or self.stopping:
            return
        self.stopping = True
        self.deadline = time.monotonic() + 1.5
        self.emit("registration", "Disconnecting...")
        try:
            self.endpoint.hangupAllCalls()
            if self.account is not None and self.registered:
                self.account.setRegistration(False)
        except pj.Error as error:
            self.emit("error", f"Disconnect: {error.reason}")

    def close(self) -> None:
        endpoint = self.endpoint
        try:
            if self.account is not None:
                self.account.shutdown()
        finally:
            self.call = None
            self.retired.clear()
            self.account = None
            try:
                if endpoint is not None:
                    endpoint.libDestroy()
            finally:
                self.endpoint = None
                self.registered = False
                self.stopping = False
                self.host = self.number = ""
                self.emit("closed", "Disconnected")
