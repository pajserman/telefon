#define TELEFON_GUI_TEST
#import "gui.m"

#include <stdio.h>

static struct phone_options options;
static int starts, stops, dials, answers, declines, hangups, lists;
static int startResult, dialResult;
static int failures;

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "Line %d failed: %s\n", __LINE__, #condition); \
        failures++; \
    } \
} while (0)

int phone_start(const struct phone_options *value)
{
    options = *value;
    starts++;
    return startResult;
}
void phone_stop(void) { stops++; }
int phone_poll(unsigned timeout) { (void)timeout; return 0; }
int phone_dial(const char *number) { (void)number; dials++; return dialResult; }
int phone_answer(void) { answers++; return 0; }
int phone_decline(void) { declines++; return 0; }
int phone_hangup(void) { hangups++; return 0; }
int phone_list(void) { lists++; return 0; }

static void pump(void)
{
    [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
}

static void event(enum phone_event value, int code, const char *detail)
{
    options.on_event(value, code, detail);
    pump();
}

int main(void)
{
    @autoreleasepool {
        [NSApplication sharedApplication];
        TelefonApp *app = [[TelefonApp alloc] init];
        activeApp = app;
        app.nullAudio = YES;
        [app buildWindow];
        CHECK(!app.callButton.enabled && !app.answerButton.enabled && !app.refreshButton.enabled);
        [app connect:nil];
        CHECK(starts == 0);
        CHECK([app.messageLabel.stringValue containsString:@"four-digit"]);

        app.serverField.stringValue = @"127.0.0.1";
        app.numberField.stringValue = @"0101";
        app.passwordField.stringValue = @"test-only-password";
        [app connect:nil];
        CHECK(starts == 1 && app.running);
        CHECK(!app.callButton.enabled && !app.serverField.enabled);
        CHECK(app.passwordField.stringValue.length == 0);
        CHECK(strcmp(options.server, "127.0.0.1") == 0 && strcmp(options.number, "0101") == 0);
        event(PHONE_READY, 200, "ready");
        CHECK(app.callButton.enabled && app.directoryLoading && lists == 1);
        const char *book = "0101\tLocal phone\n0102\tCafé workshop\n";
        options.on_phonebook(book, strlen(book));
        pump();
        CHECK(app.entries.count == 2 && app.refreshButton.enabled);
        CHECK([app.entries[1][1] isEqualToString:@"Café workshop"]);
        [app.table selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
        CHECK([app.destinationField.stringValue isEqualToString:@"0102"]);

        app.destinationField.stringValue = @"123";
        [app call:nil];
        CHECK(dials == 0);
        app.destinationField.stringValue = @"0102";
        dialResult = -1;
        [app call:nil];
        CHECK(dials == 1 && !app.busy && app.callButton.enabled);
        dialResult = 0;
        [app call:nil];
        CHECK(dials == 2 && app.busy && !app.callButton.enabled);
        event(PHONE_RINGING, 180, "ringing");
        CHECK([app.callLabel.stringValue containsString:@"Ringing"]);
        event(PHONE_CONNECTED, 200, "connected");
        CHECK(app.hangupButton.enabled && !app.answerButton.enabled);
        event(PHONE_MEDIA, 0, "RTP/PCMU");
        CHECK([app.messageLabel.stringValue containsString:@"Test mode"]);
        [app hangup:nil];
        CHECK(hangups == 1);
        event(PHONE_ENDED, 200, "Normal call clearing");
        CHECK(!app.busy && app.callButton.enabled && !app.hangupButton.enabled);

        event(PHONE_INCOMING, 180, "incoming");
        CHECK(app.answerButton.enabled && app.declineButton.enabled && !app.callButton.enabled);
        [app answer:nil];
        CHECK(answers == 1 && !app.answerButton.enabled);
        event(PHONE_CONNECTED, 200, "connected");
        event(PHONE_ENDED, 200, "ended");
        event(PHONE_INCOMING, 180, "incoming");
        [app decline:nil];
        CHECK(declines == 1 && !app.declineButton.enabled);
        event(PHONE_ENDED, 603, "Decline");
        [app refresh:nil];
        CHECK(lists == 2 && !app.refreshButton.enabled);
        event(PHONE_ERROR, 0, "phonebook server returned HTTP 500");
        CHECK(app.refreshButton.enabled && [app.messageLabel.stringValue containsString:@"HTTP 500"]);
        event(PHONE_OFFLINE, 408, "unavailable");
        CHECK(!app.callButton.enabled);

        // A queued callback from a previous connection must not revive its state.
        options.on_event(PHONE_READY, 200, "ready");
        [app disconnect];
        pump();
        CHECK(stops == 1 && !app.running && !app.ready);
        CHECK(app.password == NULL && app.passwordField.stringValue.length == 0);
        CHECK(app.serverField.enabled && app.entries.count == 0);
        app.passwordField.stringValue = @"test-only-password";
        startResult = -1;
        [app connect:nil];
        CHECK(starts == 2 && stops == 2 && !app.running && app.serverField.enabled);
        CHECK([app.messageLabel.stringValue containsString:@"Could not start"]);
        startResult = 0;
        app.passwordField.stringValue = @"test-only-password";
        [app connect:nil];
        event(PHONE_READY, 200, "ready");
        options.on_phonebook("", 0);
        pump();
        CHECK(app.entries.count == 0 && [app.directoryLabel.stringValue containsString:@"No phones"]);
        const char invalid[] = {(char)0xff};
        options.on_phonebook(invalid, sizeof(invalid));
        pump();
        CHECK([app.directoryLabel.stringValue containsString:@"invalid UTF-8"]);
        [app disconnect];
        [app.window orderOut:nil];
        if (failures == 0)
            puts("Native GUI login, call controls, phonebook, and lifecycle tests passed.");
    }
    return failures == 0 ? 0 : 1;
}
