//
//  SmoothScroll for macOS — Display-Sync Physics Engine
//  =====================================================
//  Port of SmoothScroll v5.0 (Windows) to native macOS.
//
//  How it works:
//   - Global scroll intercept: CGEventTap on kCGEventScrollWheel
//   - Only discrete (non-continuous) mouse wheels are smoothed.
//     Trackpad / Magic Mouse continuous + momentum events pass through untouched.
//   - Physics: same friction model as Windows version:
//       friction = exp(-4.6 * dt / duration), DwmFlush -> CVDisplayLink vsync
//   - Re-injection: CGEventCreateScrollWheelEvent, tagged with MAGIC
//     userData so we never re-intercept our own events.
//   - Option+Scroll -> Ctrl+Scroll channel (TradingView Y-axis zoom),
//     same as Alt+Scroll -> Ctrl+Wheel on Windows.
//
//  Build on a Mac:
//      clang -x objective-c -fobjc-arc SmoothScroll.m -o SmoothScroll \
//        -framework Cocoa -framework CoreGraphics -framework QuartzCore \
//        -framework CoreVideo -framework ServiceManagement -framework ApplicationServices -O2
//  Or:  ./build_mac.sh   (creates SmoothScroll.app bundle)
//
//  Requires: Accessibility permission (System Settings -> Privacy & Security ->
//            Accessibility -> enable SmoothScroll).
//

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreVideo/CoreVideo.h>
#import <ServiceManagement/ServiceManagement.h>
#import <ApplicationServices/ApplicationServices.h>
#import <math.h>
#import <mach/mach_time.h>

#define HOOK_MAGIC 0xBEEFDEAD
#define MIN_VEL 0.5
#define REF_DT 16.67

// ─────────── Settings ───────────
static BOOL  gOn      = YES;
static float gSpeed   = 3.5f;
static int   gDuration= 220;   // ms for velocity to reach ~1%
static int   gEasing  = 1;     // 0 Smooth, 1 Natural, 2 Snappy
static BOOL  gStartup = YES;
static BOOL  gAltCtrl = YES;   // Option+Scroll -> Ctrl+Scroll

static NSString *kOn = @"On", *kSpeed = @"Speed", *kDur = @"Duration",
                *kEase = @"Easing", *kStart = @"Startup", *kAlt = @"AltCtrl";

static void settings_save(void) {
    NSUserDefaults *d = [NSUserDefaults standardUserDefaults];
    [d setBool:gOn forKey:kOn];
    [d setFloat:gSpeed forKey:kSpeed];
    [d setInteger:gDuration forKey:kDur];
    [d setInteger:gEasing forKey:kEase];
    [d setBool:gStartup forKey:kStart];
    [d setBool:gAltCtrl forKey:kAlt];
    [d synchronize];
}

static void settings_load(void) {
    NSUserDefaults *d = [NSUserDefaults standardUserDefaults];
    if ([d objectForKey:kOn])    gOn       = [d boolForKey:kOn];
    if ([d objectForKey:kSpeed]) gSpeed    = [d floatForKey:kSpeed];
    if ([d objectForKey:kDur])   gDuration = (int)[d integerForKey:kDur];
    if ([d objectForKey:kEase])  gEasing   = (int)[d integerForKey:kEase];
    if ([d objectForKey:kStart]) gStartup  = [d boolForKey:kStart];
    if ([d objectForKey:kAlt])   gAltCtrl  = [d boolForKey:kAlt];
    if (gSpeed < 1.0f) gSpeed = 1.0f; if (gSpeed > 8.0f) gSpeed = 8.0f;
    if (gDuration < 80) gDuration = 80; if (gDuration > 400) gDuration = 400;
}

// ─────────── Login-item (Start with macOS) ───────────
static void apply_startup(void) {
    if (@available(macOS 13.0, *)) {
        NSError *err = nil;
        SMAppService *svc = [SMAppService mainAppService];
        if (gStartup) {
            [svc registerAndReturnError:&err];
        } else {
            [svc unregisterAndReturnError:&err];
        }
        (void)err;
    } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        // Fallback for macOS 12 and older.
        NSString *bid = [[NSBundle mainBundle] bundleIdentifier];
        if (bid) SMLoginItemSetEnabled((__bridge CFStringRef)bid, gStartup);
#pragma clang diagnostic pop
    }
}

// ─────────── Physics engine ───────────
static double gVel = 0, gVelH = 0;   // velocity (wheel units / frame)
static double gAcc = 0, gAccH = 0;   // sub-pixel accumulator
static BOOL   gRun = NO;
static dispatch_queue_t gQ;
static CVDisplayLinkRef gDL = NULL;
static CFMachPortRef gTap = NULL;
static mach_timebase_info_data_t gTB;
static BOOL gTBInit = NO;

static double friction_dt(double dt) {
    double f = exp(-4.6 * dt / (double)gDuration);
    switch (gEasing) {
        case 0: { double x = dt / REF_DT; f = fmin(f * (1.0 + 0.22 * x), 0.99); break; }
        case 2: { double x = dt / REF_DT; f *= pow(0.70, x); break; }
        default: break;
    }
    if (f < 0.12) f = 0.12;
    if (f > 0.99) f = 0.99;
    return f;
}

static double now_ms(void) {
    uint64_t t = mach_absolute_time();
    if (!gTBInit) { mach_timebase_info(&gTB); gTBInit = YES; }
    double ns = (double)(t * gTB.numer / gTB.denom);
    return ns / 1e6;
}

static void post_wheel(int delta, BOOL ctrl) {
    if (delta == 0) return;
    CGEventRef e = CGEventCreateScrollWheelEvent(
        NULL, kCGScrollEventUnitLine, 1, delta);
    if (!e) return;
    CGEventSetIntegerValueField(e, kCGEventSourceUserData, HOOK_MAGIC);
    if (ctrl) CGEventSetFlags(e, kCGEventFlagMaskControl);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

// DisplayLink callback — runs on a high-priority render thread.
static CVReturn display_callback(CVDisplayLinkRef dl,
    const CVTimeStamp *now, const CVTimeStamp *out,
    CVOptionFlags inF, CVOptionFlags *outF, void *ctx) {
    (void)dl; (void)now; (void)out; (void)inF; (void)outF; (void)ctx;
    static double lastMs = 0;
    double cur = now_ms();
    if (lastMs == 0) lastMs = cur;
    double dt = cur - lastMs;
    lastMs = cur;
    if (dt < 0.5) dt = 0.5;
    if (dt > 80.0) dt = 80.0;

    __block double f = friction_dt(dt);
    __block int sv = 0, sh = 0;
    __block BOOL stop = NO;
    dispatch_sync(gQ, ^{
        gVel  *= f; gVelH *= f;
        BOOL done = (fabs(gVel) < MIN_VEL && fabs(gVelH) < MIN_VEL);
        if (done) { gVel = gVelH = gAcc = gAccH = 0.0; gRun = NO; stop = YES; }
        else { gAcc += gVel; gAccH += gVelH; }
        sv = stop ? 0 : (int)gAcc;
        sh = stop ? 0 : (int)gAccH;
        if (!stop) { gAcc -= (double)sv; gAccH -= (double)sh; }
    });
    if (stop) { lastMs = 0; CVDisplayLinkStop(gDL); return kCVReturnSuccess; }
    if (sv) post_wheel(sv, NO);
    if (sh) post_wheel(sh, YES);
    return kCVReturnSuccess;
}

static void physics_kick(void) {
    dispatch_sync(gQ, ^{
        if (!gRun) {
            gRun = YES;
            if (gDL) CVDisplayLinkStart(gDL);
        }
    });
}

// ─────────── Event tap ───────────
static CGEventRef tap_callback(CGEventTapProxy proxy, CGEventType type,
                               CGEventRef event, void *refcon) {
    (void)proxy; (void)refcon;
    if (type == kCGEventTapDisabledByTimeout ||
        type == kCGEventTapDisabledByUserInput) {
        if (gTap) CGEventTapEnable(gTap, true);
        return event;
    }
    if (type != kCGEventScrollWheel) return event;
    if (!event) return NULL;

    // Ignore our own injected events.
    int64_t tag = CGEventGetIntegerValueField(event, kCGEventSourceUserData);
    if (tag == HOOK_MAGIC) return event;

    if (!gOn) return event;

    // Pass trackpad / continuous scroll straight through.
    // Trackpads already smooth; smoothing them again breaks gestures.
    int64_t cont = CGEventGetIntegerValueField(event, kCGScrollWheelEventIsContinuous);
    if (cont == 1) return event;
    int64_t phase = 0, mom = 0;
    @try {
        phase = CGEventGetIntegerValueField(event, kCGScrollWheelEventScrollPhase);
        mom   = CGEventGetIntegerValueField(event, kCGScrollWheelEventMomentumPhase);
    } @catch (NSException *e) { (void)e; }
    if (phase != 0 || mom != 0) return event;

    int64_t raw = CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis1);
    if (raw == 0) return event; // horizontal-only; leave alone

    CGEventFlags flags = CGEventGetFlags(event);
    BOOL opt = (flags & kCGEventFlagMaskAlternate) != 0;

    double f_ref = friction_dt(REF_DT);
    double imp = (double)raw * (double)gSpeed * (1.0 - f_ref);

    dispatch_sync(gQ, ^{
        if (gAltCtrl && opt) gVelH += imp;
        else                 gVel  += imp;
    });
    physics_kick();
    return NULL; // swallow original discrete tick
}

// ─────────── App UI ───────────
@interface AppDelegate : NSObject <NSApplicationDelegate>
@property (strong) NSWindow *window;
@property (strong) NSStatusItem *statusItem;
@property (strong) NSSwitch *toggle;
@property (strong) NSSlider *speedSlider, *durSlider;
@property (strong) NSTextField *speedVal, *durVal, *stateLabel;
@property (strong) NSSegmentedControl *easeSeg;
@property (strong) NSButton *startupChk, *altChk;
@end

@implementation AppDelegate

- (void)refreshLabels {
    self.speedVal.stringValue = [NSString stringWithFormat:@"%.1f×", gSpeed];
    self.durVal.stringValue   = [NSString stringWithFormat:@"%d ms", gDuration];
    self.stateLabel.stringValue = gOn ? @"● ACTIVE" : @"○ PAUSED";
    self.stateLabel.textColor = gOn
        ? [NSColor colorWithRed:0.28 green:0.78 blue:0.55 alpha:1.0]
        : [NSColor secondaryLabelColor];
    self.toggle.state = gOn ? NSControlStateValueOn : NSControlStateValueOff;
    self.easeSeg.selectedSegment = gEasing;
    self.startupChk.state = gStartup ? NSControlStateValueOn : NSControlStateValueOff;
    self.altChk.state = gAltCtrl ? NSControlStateValueOn : NSControlStateValueOff;
    NSMenuItem *t = self.statusItem.menu.itemArray[1];
    t.title = gOn ? @"⏸  Pause" : @"▶  Resume";
}

- (NSTextField *)label:(NSString *)s size:(CGFloat)sz bold:(BOOL)b color:(NSColor *)c {
    NSTextField *t = [NSTextField labelWithString:s];
    t.font = b ? [NSFont boldSystemFontOfSize:sz] : [NSFont systemFontOfSize:sz];
    t.textColor = c ?: [NSColor labelColor];
    return t;
}

- (NSBox *)card {
    NSBox *b = [[NSBox alloc] init];
    b.boxType = NSBoxCustom;
    b.fillColor = [NSColor controlBackgroundColor];
    b.borderColor = [NSColor separatorColor];
    b.borderWidth = 1.0;
    b.cornerRadius = 12.0;
    b.translatesAutoresizingMaskIntoConstraints = NO;
    return b;
}

- (void)buildUI {
    NSWindow *w = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 420, 640)
        styleMask:(NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable)
        backing:NSBackingStoreBuffered defer:NO];
    w.title = @"SmoothScroll";
    w.releasedWhenClosed = NO;
    [w center];
    self.window = w;
    NSView *root = w.contentView;
    root.wantsLayer = YES;

    NSStackView *stack = [NSStackView stackViewWithViews:@[]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.spacing = 10;
    stack.edgeInsets = NSEdgeInsetsMake(16, 20, 16, 20);
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:stack];
    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:root.topAnchor],
        [stack.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
        [stack.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
        [stack.bottomAnchor constraintLessThanOrEqualToAnchor:root.bottomAnchor],
    ]];

    // Header
    NSTextField *title = [self label:@"SmoothScroll" size:17 bold:YES color:nil];
    self.stateLabel = [self label:@"● ACTIVE" size:11 bold:YES color:nil];
    NSStackView *hdr = [NSStackView stackViewWithViews:@[title, [NSView new], self.stateLabel]];
    [stack addArrangedSubview:hdr];
    NSTextField *sub = [self label:@"Display-sync physics engine  •  macOS" size:11 bold:NO
        color:[NSColor secondaryLabelColor]];
    [stack addArrangedSubview:sub];

    // Card 1: toggle
    NSBox *c1 = [self card];
    NSStackView *r1 = [NSStackView stackViewWithViews:@[]];
    r1.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    [c1 addSubview:r1]; r1.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [r1.topAnchor constraintEqualToAnchor:c1.topAnchor constant:12],
        [r1.leadingAnchor constraintEqualToAnchor:c1.leadingAnchor constant:14],
        [r1.trailingAnchor constraintEqualToAnchor:c1.trailingAnchor constant:-14],
        [r1.bottomAnchor constraintEqualToAnchor:c1.bottomAnchor constant:-12],
    ]];
    NSStackView *t1 = [NSStackView stackViewWithViews:@[
        [self label:@"Smooth Scrolling" size:12 bold:YES color:nil],
        [self label:@"CVDisplayLink sync — frame-perfect, zero stutter" size:10 bold:NO color:[NSColor secondaryLabelColor]]
    ]];
    t1.orientation = NSUserInterfaceLayoutOrientationVertical;
    self.toggle = [[NSSwitch alloc] init];
    self.toggle.target = self;
    self.toggle.action = @selector(onToggle:);
    [r1 addArrangedSubview:t1]; [r1 addArrangedSubview:self.toggle];
    [stack addArrangedSubview:c1];

    // Card 2: speed
    NSBox *c2 = [self card];
    NSStackView *v2 = [NSStackView stackViewWithViews:@[]];
    v2.orientation = NSUserInterfaceLayoutOrientationVertical; v2.spacing = 6;
    [c2 addSubview:v2]; v2.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [v2.topAnchor constraintEqualToAnchor:c2.topAnchor constant:12],
        [v2.leadingAnchor constraintEqualToAnchor:c2.leadingAnchor constant:14],
        [v2.trailingAnchor constraintEqualToAnchor:c2.trailingAnchor constant:-14],
        [v2.bottomAnchor constraintEqualToAnchor:c2.bottomAnchor constant:-12],
    ]];
    NSStackView *h2 = [NSStackView stackViewWithViews:@[]];
    NSTextField *spT = [self label:@"Scroll Speed" size:12 bold:YES color:nil];
    self.speedVal = [self label:@"3.5×" size:12 bold:YES
        color:[NSColor colorWithRed:0.47 green:0.34 blue:0.75 alpha:1.0]];
    [h2 addArrangedSubview:spT]; [h2 addArrangedSubview:[NSView new]]; [h2 addArrangedSubview:self.speedVal];
    self.speedSlider = [NSSlider sliderWithValue:gSpeed minValue:1.0 maxValue:8.0
        target:self action:@selector(onSpeed:)];
    [v2 addArrangedSubview:h2];
    [v2 addArrangedSubview:[self label:@"Lines scrolled per wheel notch" size:10 bold:NO color:[NSColor secondaryLabelColor]]];
    [v2 addArrangedSubview:self.speedSlider];
    [stack addArrangedSubview:c2];

    // Card 3: duration
    NSBox *c3 = [self card];
    NSStackView *v3 = [NSStackView stackViewWithViews:@[]];
    v3.orientation = NSUserInterfaceLayoutOrientationVertical; v3.spacing = 6;
    [c3 addSubview:v3]; v3.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [v3.topAnchor constraintEqualToAnchor:c3.topAnchor constant:12],
        [v3.leadingAnchor constraintEqualToAnchor:c3.leadingAnchor constant:14],
        [v3.trailingAnchor constraintEqualToAnchor:c3.trailingAnchor constant:-14],
        [v3.bottomAnchor constraintEqualToAnchor:c3.bottomAnchor constant:-12],
    ]];
    NSStackView *h3 = [NSStackView stackViewWithViews:@[]];
    NSTextField *duT = [self label:@"Glide Duration" size:12 bold:YES color:nil];
    self.durVal = [self label:@"220 ms" size:12 bold:YES
        color:[NSColor colorWithRed:0.47 green:0.34 blue:0.75 alpha:1.0]];
    [h3 addArrangedSubview:duT]; [h3 addArrangedSubview:[NSView new]]; [h3 addArrangedSubview:self.durVal];
    self.durSlider = [NSSlider sliderWithValue:gDuration minValue:80 maxValue:400
        target:self action:@selector(onDur:)];
    [v3 addArrangedSubview:h3];
    [v3 addArrangedSubview:[self label:@"Time for velocity to reach 1% of start" size:10 bold:NO color:[NSColor secondaryLabelColor]]];
    [v3 addArrangedSubview:self.durSlider];
    [stack addArrangedSubview:c3];

    // Card 4: easing
    NSBox *c4 = [self card];
    NSStackView *v4 = [NSStackView stackViewWithViews:@[]];
    v4.orientation = NSUserInterfaceLayoutOrientationVertical; v4.spacing = 6;
    [c4 addSubview:v4]; v4.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [v4.topAnchor constraintEqualToAnchor:c4.topAnchor constant:12],
        [v4.leadingAnchor constraintEqualToAnchor:c4.leadingAnchor constant:14],
        [v4.trailingAnchor constraintEqualToAnchor:c4.trailingAnchor constant:-14],
        [v4.bottomAnchor constraintEqualToAnchor:c4.bottomAnchor constant:-12],
    ]];
    [v4 addArrangedSubview:[self label:@"Easing Style" size:12 bold:YES color:nil]];
    self.easeSeg = [NSSegmentedControl segmentedControlWithLabels:@[@"Smooth", @"Natural", @"Snappy"]
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(onEase:)];
    [v4 addArrangedSubview:self.easeSeg];
    [stack addArrangedSubview:c4];

    // Card 5: options
    NSBox *c5 = [self card];
    NSStackView *v5 = [NSStackView stackViewWithViews:@[]];
    v5.orientation = NSUserInterfaceLayoutOrientationVertical; v5.spacing = 4;
    [c5 addSubview:v5]; v5.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [v5.topAnchor constraintEqualToAnchor:c5.topAnchor constant:12],
        [v5.leadingAnchor constraintEqualToAnchor:c5.leadingAnchor constant:14],
        [v5.trailingAnchor constraintEqualToAnchor:c5.trailingAnchor constant:-14],
        [v5.bottomAnchor constraintEqualToAnchor:c5.bottomAnchor constant:-12],
    ]];
    self.startupChk = [NSButton checkboxWithTitle:@"Start with macOS" target:self action:@selector(onStartup:)];
    self.altChk = [NSButton checkboxWithTitle:@"⌥ Option + Scroll → Ctrl+Scroll (Y-zoom in TradingView)" target:self action:@selector(onAlt:)];
    [v5 addArrangedSubview:self.startupChk];
    [v5 addArrangedSubview:[self label:@"Run automatically at login" size:10 bold:NO color:[NSColor secondaryLabelColor]]];
    [v5 addArrangedSubview:self.altChk];
    [v5 addArrangedSubview:[self label:@"Y-axis zoom in TradingView, charts & maps" size:10 bold:NO color:[NSColor secondaryLabelColor]]];
    [stack addArrangedSubview:c5];

    NSTextField *foot = [self label:@"v5.0  CVDisplayLink sync  •  discrete mice only, trackpad untouched" size:10 bold:NO
        color:[NSColor secondaryLabelColor]];
    foot.alignment = NSTextAlignmentCenter;
    [stack addArrangedSubview:foot];

    [self refreshLabels];
}

- (void)onToggle:(id)s { gOn = (self.toggle.state == NSControlStateValueOn); settings_save(); [self refreshLabels]; }
- (void)onSpeed:(id)s  { gSpeed = (float)self.speedSlider.doubleValue; settings_save(); [self refreshLabels]; }
- (void)onDur:(id)s    { gDuration = (int)self.durSlider.doubleValue; settings_save(); [self refreshLabels]; }
- (void)onEase:(id)s   { gEasing = (int)self.easeSeg.selectedSegment; settings_save(); [self refreshLabels]; }
- (void)onStartup:(id)s { gStartup = (self.startupChk.state == NSControlStateValueOn); settings_save(); apply_startup(); }
- (void)onAlt:(id)s    { gAltCtrl = (self.altChk.state == NSControlStateValueOn); settings_save(); }

- (void)showHide:(id)s {
    if (self.window.isVisible) [self.window orderOut:s];
    else { [self.window makeKeyAndOrderFront:s]; [NSApp activateIgnoringOtherApps:YES]; }
}
- (void)togglePause:(id)s { gOn = !gOn; settings_save(); [self refreshLabels]; }
- (void)quit:(id)s { [NSApp terminate:s]; }

- (void)setupStatusItem {
    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    self.statusItem.button.title = @"⇅";
    self.statusItem.button.toolTip = @"SmoothScroll — click to open, right-click for menu";
    NSMenu *m = [[NSMenu alloc] init];
    [m addItem:[[NSMenuItem alloc] initWithTitle:@"⚙  Open Settings" action:@selector(showHide:) keyEquivalent:@""]];
    [m addItem:[[NSMenuItem alloc] initWithTitle:@"⏸  Pause" action:@selector(togglePause:) keyEquivalent:@""]];
    [m addItem:[NSMenuItem separatorItem]];
    [m addItem:[[NSMenuItem alloc] initWithTitle:@"×  Quit" action:@selector(quit:) keyEquivalent:@"q"]];
    for (NSMenuItem *i in m.itemArray) i.target = self;
    self.statusItem.menu = m;
}

- (void)checkAccessibility {
    NSDictionary *opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
    BOOL trusted = AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
    if (!trusted) {
        NSAlert *a = [[NSAlert alloc] init];
        a.messageText = @"Accessibility permission needed";
        a.informativeText = @"SmoothScroll needs Accessibility access to smooth your mouse wheel.\n\nSystem Settings → Privacy & Security → Accessibility → enable SmoothScroll, then relaunch.";
        [a addButtonWithTitle:@"OK"];
        [a runModal];
    }
}

- (void)applicationDidFinishLaunching:(NSNotification *)n {
    settings_load();
    if (gStartup) apply_startup();
    gQ = dispatch_queue_create("com.smoothscroll.physics", DISPATCH_QUEUE_SERIAL);

    // Display-synced physics clock (replaces Windows DwmFlush).
    CVDisplayLinkCreateWithActiveCGDisplays(&gDL);
    CVDisplayLinkSetOutputCallback(gDL, display_callback, NULL);

    [self buildUI];
    [self.window makeKeyAndOrderFront:nil];
    [self setupStatusItem];
    [self checkAccessibility];

    // Global scroll tap.
    CGEventMask mask = CGEventMaskBit(kCGEventScrollWheel);
    gTap = CGEventTapCreate(kCGSessionEventTap,
        kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask,
        tap_callback, NULL);
    if (!gTap) {
        NSAlert *a = [[NSAlert alloc] init];
        a.messageText = @"Event tap failed";
        a.informativeText = @"Could not install the scroll hook. Enable Accessibility permission and relaunch.";
        [a runModal];
        return;
    }
    CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, gTap, 0);
    CFRunLoopAddSource(CFRunLoopGetMain(), src, kCFRunLoopCommonModes);
    CGEventTapEnable(gTap, true);

    // Watchdog: macOS disables taps on timeout; re-enable periodically.
    [NSTimer scheduledTimerWithTimeInterval:2.0 repeats:YES block:^(NSTimer *t) {
        (void)t;
        if (gTap && !CGEventTapIsEnabled(gTap)) CGEventTapEnable(gTap, true);
    }];
}

- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)flag {
    (void)app; (void)flag;
    [self.window makeKeyAndOrderFront:nil];
    return YES;
}
@end

int main(int argc, const char *argv[]) {
    (void)argc; (void)argv;
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        AppDelegate *del = [[AppDelegate alloc] init];
        app.delegate = del;
        [app run];
    }
    if (gDL) { CVDisplayLinkStop(gDL); CVDisplayLinkRelease(gDL); }
    return 0;
}
