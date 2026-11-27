#ifndef TELEFON_PHONE_H
#define TELEFON_PHONE_H

#include <stdbool.h>
#include <stddef.h>

enum phone_event {
    PHONE_READY,
    PHONE_OFFLINE,
    PHONE_INCOMING,
    PHONE_RINGING,
    PHONE_CONNECTED,
    PHONE_ENDED,
    PHONE_MEDIA,
    PHONE_ERROR
};

struct phone_options {
    const char *server;
    const char *number;
    const char *password;
    bool null_audio;
    unsigned tone_hz;
    const char *record_file;
    void (*on_event)(enum phone_event event, int code, const char *detail);
    /* Validated UTF-8 TSV; data is valid only for the duration of the callback. */
    void (*on_phonebook)(const char *data, size_t length);
};

int phone_start(const struct phone_options *options);
int phone_poll(unsigned timeout_ms);
int phone_dial(const char *number);
int phone_answer(void);
int phone_decline(void);
int phone_hangup(void);
void phone_stop(void);
int phone_list(void);

#endif
