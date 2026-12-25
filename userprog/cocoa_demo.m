#import <Cocoa/Cocoa.h>

@interface XuCocoaCanvasView : NSView
@end

@implementation XuCocoaCanvasView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;

    // Card background
    [[NSColor colorWithRed:0.13 green:0.16 blue:0.23 alpha:1.0] setFill];
    NSRectFill(NSMakeRect(0, 0, 700, 210));

    // Accent header stripe using CoreGraphics
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx) {
        CGContextSaveGState(ctx);
        CGContextSetRGBFillColor(ctx, 0.20, 0.52, 0.96, 1.0);
        CGContextFillRect(ctx, CGRectMake(0, 202, 700, 8));

        // Color swatch cards showing live AppKit + CoreGraphics drawing
        CGContextSetRGBFillColor(ctx, 0.94, 0.36, 0.34, 1.0);
        CGContextFillRect(ctx, CGRectMake(24, 96, 148, 82));

        CGContextSetRGBFillColor(ctx, 0.96, 0.72, 0.20, 1.0);
        CGContextFillRect(ctx, CGRectMake(192, 96, 148, 82));

        CGContextSetRGBFillColor(ctx, 0.24, 0.78, 0.45, 1.0);
        CGContextFillRect(ctx, CGRectMake(360, 96, 148, 82));

        CGContextSetRGBFillColor(ctx, 0.35, 0.58, 0.98, 1.0);
        CGContextFillRect(ctx, CGRectMake(528, 96, 148, 82));

        // Pipeline bar segments
        CGContextSetRGBFillColor(ctx, 0.19, 0.24, 0.34, 1.0);
        CGContextFillRect(ctx, CGRectMake(24, 24, 652, 48));
        CGContextSetRGBFillColor(ctx, 0.24, 0.78, 0.45, 1.0);
        CGContextFillRect(ctx, CGRectMake(36, 36, 200, 24));
        CGContextSetRGBFillColor(ctx, 0.35, 0.58, 0.98, 1.0);
        CGContextFillRect(ctx, CGRectMake(250, 36, 200, 24));
        CGContextSetRGBFillColor(ctx, 0.72, 0.45, 0.98, 1.0);
        CGContextFillRect(ctx, CGRectMake(464, 36, 200, 24));
        CGContextRestoreGState(ctx);
    }

    [[NSColor colorWithRed:0.35 green:0.58 blue:0.98 alpha:1.0] setFill];
    NSRectFill(NSMakeRect(24, 80, 652, 2));
}
@end

@interface XuCocoaDelegate : NSObject
@property (assign) NSTextField *statusLabel;
@property (assign) NSInteger pings;
- (void)onPing:(id)sender;
- (void)onQuit:(id)sender;
@end

@implementation XuCocoaDelegate
- (void)onPing:(id)sender {
    (void)sender;
    self.pings += 1;
    NSString *msg = [NSString stringWithFormat:@"AppKit action ping #%ld received", (long)self.pings];
    [self.statusLabel setStringValue:msg];
    NSLog(@"%@", msg);
}

- (void)onQuit:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}
@end

int main(int argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];

        NSRect frame = NSMakeRect(260, 160, 760, 480);
        NSWindowStyleMask style = NSWindowStyleMaskTitled |
                                  NSWindowStyleMaskClosable |
                                  NSWindowStyleMaskMiniaturizable |
                                  NSWindowStyleMaskResizable;
        NSWindow *window = [[NSWindow alloc] initWithContentRect:frame
                                                       styleMask:style
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        [window setTitle:@"XuOS Cocoa - Native macOS AppKit"];
        [window setBackgroundColor:[NSColor colorWithRed:0.09 green:0.11 blue:0.16 alpha:1.0]];
        [window center];

        NSView *content = [window contentView];

        NSTextField *title = [NSTextField labelWithString:@"Hello from native macOS Cocoa!"];
        [title setFrame:NSMakeRect(30, 396, 700, 34)];
        [title setFont:[NSFont boldSystemFontOfSize:24]];
        [title setTextColor:[NSColor whiteColor]];
        [content addSubview:title];

        NSTextField *subtitle = [NSTextField labelWithString:@"Compiled with Apple clang -arch x86_64 -framework Cocoa"];
        [subtitle setFrame:NSMakeRect(30, 364, 700, 22)];
        [subtitle setFont:[NSFont systemFontOfSize:13]];
        [subtitle setTextColor:[NSColor secondaryLabelColor]];
        [content addSubview:subtitle];

        XuCocoaCanvasView *canvas = [[XuCocoaCanvasView alloc] initWithFrame:NSMakeRect(30, 134, 700, 210)];
        [content addSubview:canvas];

        NSTextField *status = [NSTextField labelWithString:@"Status: Mach-O LC_DYLD_CHAINED_FIXUPS + Ring-3 XuCocoa ready"];
        [status setFrame:NSMakeRect(30, 92, 700, 22)];
        [status setFont:[NSFont systemFontOfSize:13]];
        [status setTextColor:[NSColor colorWithRed:0.55 green:0.86 blue:0.65 alpha:1.0]];
        [content addSubview:status];

        XuCocoaDelegate *delegate = [[XuCocoaDelegate alloc] init];
        [delegate setStatusLabel:status];
        [delegate setPings:0];
        [app setDelegate:(id<NSApplicationDelegate>)delegate];

        NSButton *pingBtn = [[NSButton alloc] initWithFrame:NSMakeRect(30, 28, 170, 38)];
        [pingBtn setTitle:@"Ping AppKit"];
        [pingBtn setBezelStyle:NSBezelStyleRounded];
        [pingBtn setTarget:delegate];
        [pingBtn setAction:@selector(onPing:)];
        [content addSubview:pingBtn];

        NSButton *quitBtn = [[NSButton alloc] initWithFrame:NSMakeRect(220, 28, 130, 38)];
        [quitBtn setTitle:@"Quit"];
        [quitBtn setBezelStyle:NSBezelStyleRounded];
        [quitBtn setTarget:delegate];
        [quitBtn setAction:@selector(onQuit:)];
        [content addSubview:quitBtn];

        NSLog(@"Cocoa app ready: %@", [window title]);
        [window makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];
        [app run];
    }
    return 0;
}
