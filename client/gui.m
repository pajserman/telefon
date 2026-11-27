#import <AppKit/AppKit.h>
#import <AVFoundation/AVFoundation.h>

#include "phone.h"
#include <stdlib.h>
#include <string.h>

@interface TelefonApp : NSObject <NSApplicationDelegate, NSWindowDelegate,
                                   NSTableViewDataSource, NSTableViewDelegate>
@property NSWindow *window;
@property NSTextField *serverField;
@property NSTextField *numberField;
@property NSSecureTextField *passwordField;
@property NSTextField *destinationField;
@property NSTextField *registrationLabel;
@property NSTextField *callLabel;
@property NSTextField *messageLabel;
@property NSTextField *directoryLabel;
@property NSButton *connectButton;
@property NSButton *callButton;
@property NSButton *answerButton;
@property NSButton *declineButton;
@property NSButton *hangupButton;
@property NSButton *refreshButton;
@property NSTableView *table;
@property NSArray<NSArray<NSString *> *> *entries;
@property NSTimer *timer;
@property BOOL running;
@property BOOL connecting;
@property BOOL ready;
@property BOOL busy;
@property BOOL incoming;
@property BOOL directoryLoading;
@property BOOL nullAudio;
@property NSUInteger session;
@property char *server;
@property char *number;
@property char *password;
- (void)buildWindow;
- (void)updateControls;
- (void)connect:(id)sender;
- (void)disconnect;
- (void)beginPhone;
- (void)call:(id)sender;
- (void)answer:(id)sender;
- (void)decline:(id)sender;
- (void)hangup:(id)sender;
- (void)refresh:(id)sender;
- (void)handleEvent:(enum phone_event)event code:(int)code detail:(NSString *)detail;
- (void)handlePhonebook:(NSData *)data;
@end

static __weak TelefonApp *activeApp;

static void eventReceived(enum phone_event event, int code, const char *detail)
{
    TelefonApp *app = activeApp;
    NSUInteger session = app.session;
    NSString *text = [[NSString alloc] initWithUTF8String:detail];
    if (text == nil)
        text = @"Received invalid UTF-8 from the call engine.";
    dispatch_async(dispatch_get_main_queue(), ^{
        if (app.running && app.session == session)
            [app handleEvent:event code:code detail:text];
    });
}

static void phonebookReceived(const char *data, size_t length)
{
    TelefonApp *app = activeApp;
    NSUInteger session = app.session;
    NSData *copy = [NSData dataWithBytes:data length:length];
    dispatch_async(dispatch_get_main_queue(), ^{
        if (app.running && app.session == session)
            [app handlePhonebook:copy];
    });
}

static NSButton *button(NSString *title, id target, SEL action)
{
    NSButton *result = [NSButton buttonWithTitle:title target:target action:action];
    result.bezelStyle = NSBezelStyleRounded;
    result.accessibilityIdentifier = title;
    return result;
}

static NSStackView *row(NSArray<NSView *> *views)
{
    NSStackView *stack = [NSStackView stackViewWithViews:views];
    stack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    stack.spacing = 10;
    stack.alignment = NSLayoutAttributeCenterY;
    return stack;
}

static BOOL matches(NSString *text, NSString *pattern)
{
    return [text rangeOfString:pattern options:NSRegularExpressionSearch].location != NSNotFound;
}

@implementation TelefonApp

- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
    (void)notification;
    activeApp = self;
    self.nullAudio = [NSProcessInfo.processInfo.arguments containsObject:@"--null-audio"];
    [self buildWindow];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (void)buildWindow
{
    self.entries = @[];
    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 680, 680)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    self.window.title = @"Telefon";
    self.window.delegate = self;
    self.window.releasedWhenClosed = NO;
    self.window.minSize = NSMakeSize(680, 680);
    [self.window center];

    NSTextField *title = [NSTextField labelWithString:@"Telefon"];
    title.font = [NSFont systemFontOfSize:26 weight:NSFontWeightSemibold];
    NSTextField *subtitle = [NSTextField labelWithString:@"LAN phone • SIP/UDP • unencrypted audio"];

    self.serverField = [NSTextField textFieldWithString:@""];
    self.serverField.placeholderString = @"192.168.1.50";
    self.serverField.accessibilityLabel = @"Server address";
    self.numberField = [NSTextField textFieldWithString:@""];
    self.numberField.placeholderString = @"0101";
    self.numberField.accessibilityLabel = @"Your phone number";
    self.passwordField = [[NSSecureTextField alloc] initWithFrame:NSZeroRect];
    self.passwordField.placeholderString = @"Account password";
    self.passwordField.accessibilityLabel = @"Account password";
    [self.serverField.widthAnchor constraintEqualToConstant:240].active = YES;
    [self.numberField.widthAnchor constraintEqualToConstant:90].active = YES;
    [self.passwordField.widthAnchor constraintEqualToConstant:320].active = YES;
    self.connectButton = button(@"Connect", self, @selector(connect:));
    self.registrationLabel = [NSTextField labelWithString:@"Disconnected"];

    self.destinationField = [NSTextField textFieldWithString:@""];
    self.destinationField.placeholderString = @"Number to call";
    self.destinationField.accessibilityLabel = @"Number to call";
    [self.destinationField.widthAnchor constraintEqualToConstant:160].active = YES;
    self.callButton = button(@"Call", self, @selector(call:));
    self.answerButton = button(@"Answer", self, @selector(answer:));
    self.declineButton = button(@"Decline", self, @selector(decline:));
    self.hangupButton = button(@"Hang up", self, @selector(hangup:));
    self.callLabel = [NSTextField labelWithString:@"No active call"];

    self.refreshButton = button(@"Refresh phonebook", self, @selector(refresh:));
    self.directoryLabel = [NSTextField labelWithString:@"Connect to load phone numbers and names."];
    self.table = [[NSTableView alloc] initWithFrame:NSZeroRect];
    self.table.dataSource = self;
    self.table.delegate = self;
    self.table.target = self;
    self.table.doubleAction = @selector(callSelected:);
    self.table.rowHeight = 28;
    self.table.accessibilityLabel = @"Phonebook";
    for (NSString *name in @[@"Number", @"Name"]) {
        NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:name];
        column.title = name;
        column.width = [name isEqualToString:@"Number"] ? 100 : 440;
        [self.table addTableColumn:column];
    }
    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    scroll.documentView = self.table;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    [scroll.heightAnchor constraintGreaterThanOrEqualToConstant:200].active = YES;

    self.messageLabel = [NSTextField wrappingLabelWithString:
        @"Enter your server address, number, and password. Passwords are not saved."];
    self.messageLabel.accessibilityLabel = @"Status message";
    NSStackView *root = [NSStackView stackViewWithViews:@[
        title, subtitle,
        row(@[[NSTextField labelWithString:@"Server"], self.serverField,
              [NSTextField labelWithString:@"Number"], self.numberField]),
        row(@[self.passwordField, self.connectButton]),
        self.registrationLabel,
        row(@[self.destinationField, self.callButton, self.answerButton,
              self.declineButton, self.hangupButton]),
        self.callLabel,
        row(@[[NSTextField labelWithString:@"Phonebook"], self.refreshButton]),
        self.directoryLabel, scroll, self.messageLabel
    ]];
    root.orientation = NSUserInterfaceLayoutOrientationVertical;
    root.alignment = NSLayoutAttributeLeading;
    root.spacing = 12;
    root.translatesAutoresizingMaskIntoConstraints = NO;
    [self.window.contentView addSubview:root];
    [NSLayoutConstraint activateConstraints:@[
        [root.leadingAnchor constraintEqualToAnchor:self.window.contentView.leadingAnchor constant:24],
        [root.trailingAnchor constraintEqualToAnchor:self.window.contentView.trailingAnchor constant:-24],
        [root.topAnchor constraintEqualToAnchor:self.window.contentView.topAnchor constant:24],
        [root.bottomAnchor constraintEqualToAnchor:self.window.contentView.bottomAnchor constant:-24],
        [scroll.widthAnchor constraintEqualToAnchor:root.widthAnchor],
        [self.messageLabel.widthAnchor constraintEqualToAnchor:root.widthAnchor]
    ]];
    [self updateControls];
}

- (void)updateControls
{
    BOOL sessionActive = self.running || self.connecting;
    self.serverField.enabled = self.numberField.enabled = self.passwordField.enabled = !sessionActive;
    self.connectButton.title = sessionActive ? @"Disconnect" : @"Connect";
    self.destinationField.enabled = self.running && !self.busy;
    self.callButton.enabled = self.ready && !self.busy;
    self.answerButton.enabled = self.incoming;
    self.declineButton.enabled = self.incoming;
    self.hangupButton.enabled = self.busy;
    self.refreshButton.enabled = self.running && !self.directoryLoading;
}

- (void)connect:(id)sender
{
    (void)sender;
    if (self.running || self.connecting) {
        [self disconnect];
        return;
    }
    NSString *host = [self.serverField.stringValue
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    NSString *number = self.numberField.stringValue;
    NSString *password = self.passwordField.stringValue;
    if (host.length == 0 || host.length > 253 ||
        !matches(host, @"\\A[A-Za-z0-9.-]+\\z") ||
        !matches(number, @"\\A[0-9]{4}\\z") ||
        [password lengthOfBytesUsingEncoding:NSUTF8StringEncoding] == 0 ||
        [password lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 255 ||
        [password rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].location != NSNotFound) {
        self.messageLabel.stringValue = @"Use a server hostname or IPv4 address, a four-digit number, and a password (1–255 bytes).";
        return;
    }
    self.server = strdup(host.UTF8String);
    self.number = strdup(number.UTF8String);
    self.password = strdup(password.UTF8String);
    self.session++;
    self.connecting = YES;
    self.passwordField.stringValue = @"";
    [self updateControls];
    if (self.server == NULL || self.number == NULL || self.password == NULL) {
        [self disconnect];
        self.messageLabel.stringValue = @"Unable to allocate connection settings.";
        return;
    }
    if (self.nullAudio) {
        [self beginPhone];
        return;
    }
    AVAuthorizationStatus permission = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if (permission == AVAuthorizationStatusAuthorized) {
        [self beginPhone];
    } else if (permission == AVAuthorizationStatusNotDetermined) {
        self.messageLabel.stringValue = @"Allow microphone access to make voice calls.";
        NSUInteger session = self.session;
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (!self.connecting || self.session != session)
                    return;
                if (granted)
                    [self beginPhone];
                else {
                    [self disconnect];
                    self.messageLabel.stringValue = @"Microphone access denied. Enable Telefon in System Settings → Privacy & Security → Microphone, then reconnect.";
                }
            });
        }];
    } else {
        [self disconnect];
        self.messageLabel.stringValue = @"Microphone access denied. Enable Telefon in System Settings → Privacy & Security → Microphone, then reconnect.";
    }
}

- (void)beginPhone
{
    self.connecting = NO;
    self.running = YES;
    struct phone_options options = {
        .server = self.server, .number = self.number, .password = self.password,
        .null_audio = self.nullAudio, .on_event = eventReceived, .on_phonebook = phonebookReceived
    };
    self.registrationLabel.stringValue = @"Registering…";
    self.messageLabel.stringValue = @"Connecting to the server…";
    if (phone_start(&options) != 0) {
        [self disconnect];
        self.messageLabel.stringValue = @"Could not start the phone. Check the server settings, audio devices, and terminal logs.";
        return;
    }
    self.timer = [NSTimer timerWithTimeInterval:0.02 target:self
        selector:@selector(pollPhone:) userInfo:nil repeats:YES];
    [NSRunLoop.mainRunLoop addTimer:self.timer forMode:NSRunLoopCommonModes];
    [self updateControls];
}

- (void)pollPhone:(NSTimer *)timer
{
    (void)timer;
    if (self.running && phone_poll(0) != 0) {
        [self disconnect];
        self.messageLabel.stringValue = @"The phone event loop failed. Reconnect and check terminal logs.";
    }
}

- (void)disconnect
{
    self.session++;
    [self.timer invalidate];
    self.timer = nil;
    if (self.running)
        phone_stop();
    self.running = self.connecting = self.ready = self.busy = self.incoming = NO;
    self.directoryLoading = NO;
    free(self.server);
    free(self.number);
    if (self.password != NULL) {
        size_t length = strlen(self.password);
        volatile char *secret = self.password;
        for (size_t i = 0; i < length; ++i)
            secret[i] = 0;
        free(self.password);
    }
    self.server = self.number = self.password = NULL;
    self.passwordField.stringValue = @"";
    self.entries = @[];
    [self.table reloadData];
    self.registrationLabel.stringValue = @"Disconnected";
    self.callLabel.stringValue = @"No active call";
    self.directoryLabel.stringValue = @"Connect to load phone numbers and names.";
    self.messageLabel.stringValue = @"Disconnected. Enter the password again to reconnect.";
    [self updateControls];
}

- (void)handleEvent:(enum phone_event)event code:(int)code detail:(NSString *)detail
{
    switch (event) {
        case PHONE_READY:
            self.ready = YES;
            self.registrationLabel.stringValue = [NSString stringWithFormat:@"Registered as %s", self.number];
            self.messageLabel.stringValue = @"Ready to call.";
            if (!self.directoryLoading)
                [self refresh:nil];
            break;
        case PHONE_OFFLINE:
            self.ready = NO;
            self.registrationLabel.stringValue = [NSString stringWithFormat:@"Registration unavailable (%d)", code];
            self.messageLabel.stringValue = @"Check the address, password, and UDP 5060. The phone will retry registration.";
            break;
        case PHONE_INCOMING:
            self.busy = self.incoming = YES;
            self.callLabel.stringValue = @"Incoming call — Answer or Decline";
            self.messageLabel.stringValue = detail;
            [self.window makeKeyAndOrderFront:nil];
            NSBeep();
            break;
        case PHONE_RINGING:
            self.callLabel.stringValue = @"Ringing…";
            break;
        case PHONE_CONNECTED:
            self.busy = YES;
            self.incoming = NO;
            self.callLabel.stringValue = @"In call";
            self.messageLabel.stringValue = @"Call connected. Audio uses the default microphone and speakers.";
            break;
        case PHONE_MEDIA:
            self.messageLabel.stringValue = self.nullAudio ? @"Test mode: no microphone or speaker." : @"Audio active.";
            break;
        case PHONE_ENDED:
            self.busy = self.incoming = NO;
            self.callLabel.stringValue = @"No active call";
            self.messageLabel.stringValue = [NSString stringWithFormat:@"Call ended (%d): %@", code, detail];
            break;
        case PHONE_ERROR:
            self.messageLabel.stringValue = [NSString stringWithFormat:@"Error (%d): %@", code, detail];
            if (self.directoryLoading) {
                self.directoryLoading = NO;
                self.directoryLabel.stringValue = @"Phonebook may be stale. Refresh to retry (TCP 8081).";
            }
            break;
    }
    [self updateControls];
}

- (void)call:(id)sender
{
    (void)sender;
    if (!self.ready || self.busy)
        return;
    NSString *destination = self.destinationField.stringValue;
    if (!matches(destination, @"\\A[0-9]{4}\\z")) {
        self.messageLabel.stringValue = @"Enter a four-digit number to call.";
        return;
    }
    self.busy = YES;
    self.callLabel.stringValue = [NSString stringWithFormat:@"Calling %@…", destination];
    if (phone_dial(destination.UTF8String) != 0) {
        self.busy = NO;
        self.callLabel.stringValue = @"No active call";
    }
    [self updateControls];
}

- (void)answer:(id)sender
{
    (void)sender;
    if (self.incoming && phone_answer() == 0)
        self.incoming = NO;
    [self updateControls];
}

- (void)decline:(id)sender
{
    (void)sender;
    if (self.incoming && phone_decline() == 0)
        self.incoming = NO;
    [self updateControls];
}

- (void)hangup:(id)sender
{
    (void)sender;
    if (self.busy)
        phone_hangup();
}

- (void)refresh:(id)sender
{
    (void)sender;
    if (!self.running || self.directoryLoading)
        return;
    self.directoryLoading = YES;
    self.directoryLabel.stringValue = @"Loading phonebook…";
    if (phone_list() != 0)
        self.directoryLoading = NO;
    [self updateControls];
}

- (void)handlePhonebook:(NSData *)data
{
    self.directoryLoading = NO;
    NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (text == nil) {
        self.directoryLabel.stringValue = @"Phonebook contains invalid UTF-8. Refresh to retry.";
        [self updateControls];
        return;
    }
    NSMutableArray<NSArray<NSString *> *> *entries = [NSMutableArray array];
    for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
        if (line.length == 0)
            continue;
        NSArray<NSString *> *fields = [line componentsSeparatedByString:@"\t"];
        if (fields.count != 2 || !matches(fields[0], @"\\A[0-9]{4}\\z")) {
            self.directoryLabel.stringValue = @"Invalid phonebook response. Refresh to retry.";
            [self updateControls];
            return;
        }
        [entries addObject:fields];
    }
    self.entries = entries;
    [self.table reloadData];
    self.directoryLabel.stringValue = entries.count == 0 ? @"No phones provisioned." :
        @"Select a phone to fill its number, or double-click to call.";
    [self updateControls];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView
{
    (void)tableView;
    return (NSInteger)self.entries.count;
}

- (NSView *)tableView:(NSTableView *)tableView viewForTableColumn:(NSTableColumn *)column row:(NSInteger)index
{
    (void)tableView;
    NSUInteger field = [column.identifier isEqualToString:@"Number"] ? 0 : 1;
    return [NSTextField labelWithString:self.entries[(NSUInteger)index][field]];
}

- (void)tableViewSelectionDidChange:(NSNotification *)notification
{
    (void)notification;
    NSInteger index = self.table.selectedRow;
    if (index >= 0 && (NSUInteger)index < self.entries.count && !self.busy)
        self.destinationField.stringValue = self.entries[(NSUInteger)index][0];
}

- (void)callSelected:(id)sender
{
    (void)sender;
    NSInteger index = self.table.clickedRow;
    if (index >= 0 && (NSUInteger)index < self.entries.count && !self.busy) {
        self.destinationField.stringValue = self.entries[(NSUInteger)index][0];
        [self call:nil];
    }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)application
{
    (void)application;
    return YES;
}

- (void)windowWillClose:(NSNotification *)notification
{
    (void)notification;
    [self disconnect];
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
    (void)notification;
    [self disconnect];
}

@end

#ifndef TELEFON_GUI_TEST
int main(void)
{
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu *menu = [[NSMenu alloc] init];
        NSMenuItem *applicationItem = [[NSMenuItem alloc] init];
        NSMenu *applicationMenu = [[NSMenu alloc] initWithTitle:@"Telefon"];
        [applicationMenu addItemWithTitle:@"Quit Telefon" action:@selector(terminate:) keyEquivalent:@"q"];
        applicationItem.submenu = applicationMenu;
        [menu addItem:applicationItem];
        NSMenuItem *editItem = [[NSMenuItem alloc] init];
        NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
        [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
        [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
        [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
        [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
        editItem.submenu = editMenu;
        [menu addItem:editItem];
        app.mainMenu = menu;
        __attribute__((objc_precise_lifetime)) TelefonApp *delegate = [[TelefonApp alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
#endif
