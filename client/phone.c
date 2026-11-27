#include "phone.h"

#include <pjsua-lib/pjsua.h>
#include <pjmedia/tonegen.h>
#include <pjlib-util/http_client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PHONEBOOK_LIMIT (4 * 1024 * 1024)

static struct {
    struct phone_options options;
    pjsua_acc_id account;
    pjsua_call_id call;
    pjsua_recorder_id recorder;
    pjsua_conf_port_id tone_slot;
    pjmedia_port *tone;
    pj_pool_t *pool;
    bool created;
    bool ready;
    bool media_connected;
    bool stopping;
    pj_pool_t *directory_pool;
    pj_http_req *directory_request;
    char *directory_body;
    size_t directory_size;
    size_t directory_capacity;
    bool directory_done;
} phone;

static void emit(enum phone_event event, int code, const char *detail)
{
    if (!phone.stopping || event == PHONE_ERROR)
        phone.options.on_event(event, code, detail);
}

static int check(pj_status_t status, const char *operation)
{
    if (status == PJ_SUCCESS)
        return 0;
    char message[PJ_ERR_MSG_SIZE];
    char detail[PJ_ERR_MSG_SIZE + 100];
    pj_strerror(status, message, sizeof(message));
    snprintf(detail, sizeof(detail), "%s: %s", operation, message);
    emit(PHONE_ERROR, status, detail);
    return -1;
}

static bool valid_number(const char *number)
{
    if (strlen(number) != 4)
        return false;
    for (unsigned i = 0; i < 4; ++i)
        if (number[i] < '0' || number[i] > '9')
            return false;
    return true;
}

static void directory_cleanup(void)
{
    if (phone.directory_request != NULL)
        pj_http_req_destroy(phone.directory_request);
    if (phone.directory_pool != NULL)
        pj_pool_release(phone.directory_pool);
    free(phone.directory_body);
    phone.directory_request = NULL;
    phone.directory_pool = NULL;
    phone.directory_body = NULL;
    phone.directory_size = phone.directory_capacity = 0;
    phone.directory_done = false;
}

static void directory_fail(pj_http_req *request, const char *detail)
{
    emit(PHONE_ERROR, 0, detail);
    pj_http_req_cancel(request, PJ_FALSE);
    phone.directory_done = true;
}

static void directory_complete(pj_http_req *request, pj_status_t status, const pj_http_resp *response);

static void directory_response(pj_http_req *request, const pj_http_resp *response)
{
    if (response->status_code != 200) {
        char detail[100];
        snprintf(detail, sizeof(detail), "phonebook server returned HTTP %u", response->status_code);
        directory_fail(request, detail);
        return;
    }
    bool correct_type = false;
    for (unsigned i = 0; i < response->headers.count; ++i) {
        const pj_http_header_elmt *header = &response->headers.header[i];
        if (pj_stricmp2(&header->name, "Content-Type") == 0 &&
            pj_stricmp2(&header->value, "text/tab-separated-values; charset=utf-8") == 0)
            correct_type = true;
    }
    if (!correct_type || response->content_length < 0 ||
        response->content_length > PHONEBOOK_LIMIT) {
        directory_fail(request, "invalid or oversized phonebook response");
        return;
    }
    // PJSIP may omit on_complete for a zero-length body. The headers finish it.
    if (response->content_length == 0) {
        directory_complete(request, PJ_SUCCESS, response);
        pj_http_req_cancel(request, PJ_FALSE);
    }
}

static void directory_data(pj_http_req *request, void *data, pj_size_t size)
{
    if (phone.directory_done)
        return;
    if (size > PHONEBOOK_LIMIT - phone.directory_size) {
        directory_fail(request, "phonebook response is too large");
        return;
    }
    size_t needed = phone.directory_size + size + 1;
    if (needed > phone.directory_capacity) {
        char *buffer = realloc(phone.directory_body, needed);
        if (buffer == NULL) {
            directory_fail(request, "cannot allocate phonebook buffer");
            return;
        }
        phone.directory_body = buffer;
        phone.directory_capacity = needed;
    }
    memcpy(phone.directory_body + phone.directory_size, data, size);
    phone.directory_size += size;
    phone.directory_body[phone.directory_size] = '\0';
}

static bool directory_valid(void)
{
    size_t offset = 0;
    while (offset < phone.directory_size) {
        if (phone.directory_size - offset < 7)
            return false;
        for (size_t i = 0; i < 4; ++i)
            if (phone.directory_body[offset + i] < '0' || phone.directory_body[offset + i] > '9')
                return false;
        if (phone.directory_body[offset + 4] != '\t')
            return false;
        offset += 5;
        size_t start = offset;
        while (offset < phone.directory_size && phone.directory_body[offset] != '\n') {
            unsigned char c = (unsigned char)phone.directory_body[offset++];
            if (c < 32 || c == 127)
                return false;
        }
        if (offset == start || offset == phone.directory_size)
            return false;
        ++offset;
    }
    return true;
}

static void directory_complete(pj_http_req *request, pj_status_t status, const pj_http_resp *response)
{
    (void)request;
    if (phone.directory_done)
        return;
    phone.directory_done = true;
    if (check(status, "fetch phonebook (check server TCP 8081)") != 0)
        return;
    if (response == NULL || response->status_code != 200 ||
        response->content_length < 0 || (size_t)response->content_length != phone.directory_size ||
        !directory_valid()) {
        emit(PHONE_ERROR, 0, "invalid or truncated phonebook response");
        return;
    }
    if (phone.options.on_phonebook != NULL) {
        phone.options.on_phonebook(phone.directory_body != NULL ? phone.directory_body : "",
                                   phone.directory_size);
        return;
    }
    puts("Phonebook:");
    if (phone.directory_size == 0)
        puts("(no phones provisioned)");
    else {
        puts("Number\tName");
        fwrite(phone.directory_body, 1, phone.directory_size, stdout);
    }
}

int phone_list(void)
{
    if (phone.directory_done)
        directory_cleanup();
    if (phone.directory_request != NULL) {
        emit(PHONE_ERROR, 0, "phonebook request is already in progress");
        return -1;
    }
    phone.directory_pool = pjsua_pool_create("phonebook", 1024, 1024);
    if (phone.directory_pool == NULL) {
        emit(PHONE_ERROR, 0, "cannot allocate phonebook request");
        return -1;
    }
    char url_buffer[320];
    snprintf(url_buffer, sizeof(url_buffer), "http://%s:8081/phonebook", phone.options.server);
    pj_str_t url = pj_str(url_buffer);
    pj_http_req_param parameters;
    pj_http_req_param_default(&parameters);
    parameters.timeout.sec = 5;
    parameters.timeout.msec = 0;
    pj_http_req_callback callbacks = {0};
    callbacks.on_response = directory_response;
    callbacks.on_data_read = directory_data;
    callbacks.on_complete = directory_complete;
    pjsip_endpoint *endpoint = pjsua_get_pjsip_endpt();
    if (check(pj_http_req_create(phone.directory_pool, &url,
            pjsip_endpt_get_timer_heap(endpoint), pjsip_endpt_get_ioqueue(endpoint),
            &parameters, &callbacks, &phone.directory_request), "create phonebook request") != 0 ||
        check(pj_http_req_start(phone.directory_request), "fetch phonebook (check server TCP 8081)") != 0) {
        directory_cleanup();
        return -1;
    }
    return 0;
}

static void connect_audio(pjsua_call_id call)
{
    pjsua_call_info info;
    if (phone.stopping || call != phone.call || phone.media_connected)
        return;
    if (check(pjsua_call_get_info(call, &info), "read call media") != 0)
        return;
    if (info.state != PJSIP_INV_STATE_CONFIRMED || info.media_status != PJSUA_CALL_MEDIA_ACTIVE)
        return;
    pjsua_conf_port_id source = phone.tone_slot == PJSUA_INVALID_ID ? 0 : phone.tone_slot;
    pjsua_conf_port_id sink = phone.recorder == PJSUA_INVALID_ID
        ? 0 : pjsua_recorder_get_conf_port(phone.recorder);
    if (check(pjsua_conf_connect(source, info.conf_slot), "connect audio input") != 0 ||
        check(pjsua_conf_connect(info.conf_slot, sink), "connect audio output") != 0) {
        check(pjsua_call_hangup(call, 500, NULL, NULL), "end call after audio error");
        return;
    }
    phone.media_connected = true;
    emit(PHONE_MEDIA, 0, "RTP/PCMU");
}

static void registration_changed(pjsua_acc_id account, pjsua_reg_info *event)
{
    (void)event;
    pjsua_acc_info info;
    if (check(pjsua_acc_get_info(account, &info), "read registration") != 0)
        return;
    phone.ready = info.status >= 200 && info.status < 300 && info.expires > 0;
    emit(phone.ready ? PHONE_READY : PHONE_OFFLINE, info.status,
         phone.ready ? "ready" : "unavailable");
}

static void incoming(pjsua_acc_id account, pjsua_call_id call, pjsip_rx_data *message)
{
    (void)account;
    (void)message;
    if (phone.call != PJSUA_INVALID_ID) {
        check(pjsua_call_answer(call, 486, NULL, NULL), "reject second call");
        return;
    }
    phone.call = call;
    phone.media_connected = false;
    if (check(pjsua_call_answer(call, 180, NULL, NULL), "signal ringing") == 0)
        emit(PHONE_INCOMING, 180, "use answer or decline");
}

static void call_changed(pjsua_call_id call, pjsip_event *event)
{
    (void)event;
    pjsua_call_info info;
    if (check(pjsua_call_get_info(call, &info), "read call state") != 0)
        return;
    if (phone.call == PJSUA_INVALID_ID && info.state == PJSIP_INV_STATE_CALLING)
        phone.call = call;
    if (call != phone.call)
        return;
    if (info.state == PJSIP_INV_STATE_EARLY)
        emit(PHONE_RINGING, info.last_status, "ringing");
    else if (info.state == PJSIP_INV_STATE_CONFIRMED) {
        emit(PHONE_CONNECTED, info.last_status, "connected");
        connect_audio(call);
    } else if (info.state == PJSIP_INV_STATE_DISCONNECTED) {
        char reason[160];
        snprintf(reason, sizeof(reason), "%.*s", (int)info.last_status_text.slen,
                 info.last_status_text.ptr);
        phone.call = PJSUA_INVALID_ID;
        phone.media_connected = false;
        emit(PHONE_ENDED, info.last_status, reason);
    }
}

static void media_changed(pjsua_call_id call)
{
    if (phone.stopping || call != phone.call)
        return;
    pjsua_call_info info;
    if (check(pjsua_call_get_info(call, &info), "read media state") != 0)
        return;
    if (info.media_status == PJSUA_CALL_MEDIA_ERROR) {
        emit(PHONE_ERROR, 0, "audio negotiation failed");
        check(pjsua_call_hangup(call, 500, NULL, NULL), "end failed audio call");
        return;
    }
    if (info.media_status != PJSUA_CALL_MEDIA_ACTIVE)
        phone.media_connected = false;
    connect_audio(call);
}

static int configure_test_audio(void)
{
    if (phone.options.null_audio && check(pjsua_set_null_snd_dev(), "select null audio") != 0)
        return -1;
    if (phone.options.tone_hz != 0) {
        phone.pool = pjsua_pool_create("telefon-tone", 1024, 1024);
        if (phone.pool == NULL) {
            emit(PHONE_ERROR, 0, "cannot allocate tone generator");
            return -1;
        }
        if (check(pjmedia_tonegen_create(phone.pool, 8000, 1, 160, 16, 0, &phone.tone),
                  "create test tone") != 0)
            return -1;
        pjmedia_tone_desc tone = {0};
        tone.freq1 = (short)phone.options.tone_hz;
        tone.on_msec = 1000;
        if (check(pjmedia_tonegen_play(phone.tone, 1, &tone, PJMEDIA_TONEGEN_LOOP),
                  "start test tone") != 0 ||
            check(pjsua_conf_add_port(phone.pool, phone.tone, &phone.tone_slot),
                  "attach test tone") != 0)
            return -1;
    }
    if (phone.options.record_file != NULL) {
        pj_str_t path = pj_str((char *)phone.options.record_file);
        if (check(pjsua_recorder_create(&path, 0, NULL, 0, 0, &phone.recorder),
                  "create WAV recording") != 0)
            return -1;
    }
    return 0;
}

int phone_start(const struct phone_options *options)
{
    memset(&phone, 0, sizeof(phone));
    phone.options = *options;
    phone.call = phone.account = phone.recorder = phone.tone_slot = PJSUA_INVALID_ID;
    if (!valid_number(options->number)) {
        emit(PHONE_ERROR, 0, "extension must contain exactly four ASCII digits");
        return -1;
    }
    if (check(pjsua_create(), "initialize PJSIP") != 0)
        return -1;
    phone.created = true;
    pjsua_config ua;
    pjsua_logging_config logging;
    pjsua_media_config media;
    pjsua_config_default(&ua);
    pjsua_logging_config_default(&logging);
    pjsua_media_config_default(&media);
    ua.thread_cnt = 0;
    ua.max_calls = 2;
    ua.cb.on_incoming_call = incoming;
    ua.cb.on_call_state = call_changed;
    ua.cb.on_call_media_state = media_changed;
    ua.cb.on_reg_state2 = registration_changed;
    logging.msg_logging = PJ_FALSE;
    logging.level = 2;
    logging.console_level = 1;
    media.clock_rate = media.snd_clock_rate = 8000;
    media.audio_frame_ptime = 20;
    media.no_vad = PJ_TRUE;
    if (check(pjsua_init(&ua, &logging, &media), "configure PJSIP") != 0)
        return -1;

    pjsua_transport_config transport;
    pjsua_transport_id transport_id;
    pjsua_transport_config_default(&transport);
    transport.port = 0;
    if (check(pjsua_transport_create(PJSIP_TRANSPORT_UDP, &transport, &transport_id),
              "create UDP transport") != 0)
        return -1;
    pj_str_t all_codecs = pj_str("*");
    pj_str_t pcmu = pj_str("PCMU/8000");
    if (check(pjsua_codec_set_priority(&all_codecs, 0), "disable other codecs") != 0 ||
        check(pjsua_codec_set_priority(&pcmu, PJMEDIA_CODEC_PRIO_HIGHEST), "enable PCMU") != 0 ||
        check(pjsua_start(), "start PJSIP") != 0 || configure_test_audio() != 0)
        return -1;

    char identity[320], registrar[300];
    snprintf(identity, sizeof(identity), "sip:%s@%s:5060", options->number, options->server);
    snprintf(registrar, sizeof(registrar), "sip:%s:5060", options->server);
    pjsua_acc_config account;
    pjsua_acc_config_default(&account);
    account.id = pj_str(identity);
    account.reg_uri = pj_str(registrar);
    account.transport_id = transport_id;
    account.reg_timeout = 120;
    account.reg_retry_interval = 30;
    account.reg_first_retry_interval = 2;
    account.reg_retry_random_interval = 1;
    account.use_srtp = PJMEDIA_SRTP_DISABLED;
    account.cred_count = 1;
    account.cred_info[0].realm = pj_str("*");
    account.cred_info[0].scheme = pj_str("digest");
    account.cred_info[0].username = pj_str((char *)options->number);
    account.cred_info[0].data_type = PJSIP_CRED_DATA_PLAIN_PASSWD;
    account.cred_info[0].data = pj_str((char *)options->password);
    return check(pjsua_acc_add(&account, PJ_TRUE, &phone.account), "register account");
}

int phone_poll(unsigned timeout_ms)
{
    int result = pjsua_handle_events(timeout_ms);
    if (phone.directory_done)
        directory_cleanup();
    if (result < 0)
        return check(-result, "process SIP events");
    return 0;
}

int phone_dial(const char *number)
{
    if (!valid_number(number) || !phone.ready || phone.call != PJSUA_INVALID_ID) {
        emit(PHONE_ERROR, 0, "dial requires a four-digit number, ready registration, and no active call");
        return -1;
    }
    char destination[320];
    snprintf(destination, sizeof(destination), "sip:%s@%s:5060", number, phone.options.server);
    pj_str_t uri = pj_str(destination);
    pjsua_call_setting settings;
    pjsua_call_setting_default(&settings);
    settings.vid_cnt = 0;
    phone.media_connected = false;
    return check(pjsua_call_make_call(phone.account, &uri, &settings, NULL, NULL, &phone.call),
                 "dial destination");
}

static bool awaiting_answer(void)
{
    if (phone.call == PJSUA_INVALID_ID)
        return false;
    pjsua_call_info info;
    if (check(pjsua_call_get_info(phone.call, &info), "read incoming call") != 0)
        return false;
    return info.role == PJSIP_ROLE_UAS &&
        (info.state == PJSIP_INV_STATE_INCOMING || info.state == PJSIP_INV_STATE_EARLY);
}

int phone_answer(void)
{
    if (!awaiting_answer()) {
        emit(PHONE_ERROR, 0, "no incoming call to answer");
        return -1;
    }
    pjsua_call_setting settings;
    pjsua_call_setting_default(&settings);
    settings.vid_cnt = 0;
    return check(pjsua_call_answer2(phone.call, &settings, 200, NULL, NULL), "answer call");
}

int phone_decline(void)
{
    if (!awaiting_answer()) {
        emit(PHONE_ERROR, 0, "no incoming call to decline");
        return -1;
    }
    return check(pjsua_call_answer(phone.call, 603, NULL, NULL), "decline call");
}

int phone_hangup(void)
{
    if (phone.call == PJSUA_INVALID_ID) {
        emit(PHONE_ERROR, 0, "no call to hang up");
        return -1;
    }
    return check(pjsua_call_hangup(phone.call, 0, NULL, NULL), "hang up call");
}

void phone_stop(void)
{
    if (!phone.created)
        return;
    phone.stopping = true;
    directory_cleanup();
    pjsua_call_hangup_all();
    if (phone.recorder != PJSUA_INVALID_ID)
        check(pjsua_recorder_destroy(phone.recorder), "close WAV recording");
    if (phone.tone_slot != PJSUA_INVALID_ID)
        check(pjsua_conf_remove_port(phone.tone_slot), "detach test tone");
    if (phone.tone != NULL)
        check(pjmedia_port_destroy(phone.tone), "destroy test tone");
    if (phone.pool != NULL)
        pj_pool_release(phone.pool);
    check(pjsua_destroy(), "stop PJSIP");
    phone.created = false;
}
