// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#include "BaseView.h"
#import "TextUtil.h"
#import "AppDelegate.h"

#import <Foundation/Foundation.h>
#import <CoreMotion/CoreMotion.h>
#import <UIKit/UIKit.h>

#include "internal.h"


static int                  g_AccelerometerEnabled = 0;
static double               g_AccelerometerFrequency = 1.0 / 60.0;
static CMMotionManager*     g_MotionManager = nil;
static int                  g_PreferredFrameRate = 0;

// AppDelegate.m
extern UIWindow*            g_ApplicationWindow;
extern AppDelegate*         g_ApplicationDelegate;

static BaseView*            g_BaseView = 0;
static const uint8_t        MAX_INSET_REFRESH_ATTEMPTS = 2;

// On iPhone Duo a window without a controller can report portrait insets in
// landscape. UIKit must finish the controller's appearance before teardown.
@interface DMSafeAreaReferenceController : UIViewController
@property (nonatomic, readonly) BOOL appeared;
@property (nonatomic) BOOL requestedRefresh;
@end

@implementation DMSafeAreaReferenceController
- (void)viewDidAppear:(BOOL)animated
{
    [super viewDidAppear:animated];
    _appeared = YES;
}

@end

@implementation BaseView
{
    uint8_t _insetRefreshAttempts;
    BOOL _reportedTemporaryInsets;
    BOOL _checkWindowInsetsAfterPresentation;
    UIEdgeInsets _windowInsetsBeforePresentation;
    UIWindow* _insetReferenceWindow;
}

NSString *const FAKE_STRING = @"Abcd";

+ (Class)layerClass
{
    [self doesNotRecognizeSelector:_cmd];
    return nil;
}

- (id) init {
    self = [super init];
    if (self != nil) {
        [self setSwapInterval: 1];
        markedText = [[NSMutableString alloc] initWithCapacity:128];
        // This hack needed to make sure backspace long press works fine.
        fakeText = FAKE_STRING;
    }

    dmNativeInput.MouseEmulationTouch = 0;
    return self;
}

- (id)initWithFrame:(CGRect)frame
{
    self.multipleTouchEnabled = YES;
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    g_BaseView = self;
    if ((self = [super initWithFrame:frame]))
    {
        [self setupView];
    }

    markedText = [[NSMutableString alloc] initWithCapacity:128];
    fakeText = FAKE_STRING;

    dmNativeInput.MouseEmulationTouch = 0;
    for (int i = 0; i < NATIVE_MAX_TOUCH; ++i)
    {
        dmNativeInput.Touch[i].Id = i;
        dmNativeInput.Touch[i].Reference = 0x0;
        dmNativeInput.Touch[i].Phase = NATIVE_PHASE_IDLE;
    }

    return self;
}

- (void)setupView
{
}

- (void)teardownView
{
}

//========================================================================
// UITextInput protocol methods
//
// These are used for;
//   * Keyboard input (insertText:)
//   * Keeping track of "marked text" (unfinished keyboard input)
//========================================================================

- (UITextRange *)selectedTextRange {
    // We always return the "caret" position as the end of the marked text
    return [IndexedRange rangeWithNSRange:NSMakeRange(markedText.length, 0)];
}

- (UITextRange *)markedTextRange {
    return [IndexedRange rangeWithNSRange:NSMakeRange(0, markedText.length)];
}

- (void)unmarkText {
    if ([markedText length] > 0) {
        [self insertText: markedText];

        // Clear marked text
        [inputDelegate textWillChange: self];
        [markedText setString: @""];
        [inputDelegate textDidChange: self];
        dmNativeSetMarkedText("");
    }
}

- (NSString *)textInRange:(UITextRange *)range
{
    IndexedRange* _range = (IndexedRange*)range;
    NSString* sub_string = [markedText length] < _range.range.length ? [fakeText substringWithRange:_range.range] : [markedText substringWithRange:_range.range];
    return sub_string;
}

- (void)replaceRange:(UITextRange *)range
            withText:(NSString *)text
{
    IndexedRange* _range = (IndexedRange*)range;
    [markedText replaceCharactersInRange:_range.range withString:text];
}

- (UITextRange *)textRangeFromPosition:(UITextPosition *)fromPosition
                            toPosition:(UITextPosition *)toPosition
{
    IndexedPosition *from = (IndexedPosition *)fromPosition;
    IndexedPosition *to = (IndexedPosition *)toPosition;
    NSRange range = NSMakeRange(MIN(from.index, to.index), ABS(to.index - from.index));
    return [IndexedRange rangeWithNSRange:range];
}

- (UITextPosition *)positionFromPosition:(UITextPosition *)position
                                  offset:(NSInteger)offset
{
    IndexedPosition *pos = (IndexedPosition *)position;
    NSInteger end = pos.index + offset;
    NSString* string = markedText.length != 0 ? markedText : fakeText;
    if (end > [string length] || end < 0)
        return nil;
    return [IndexedPosition positionWithIndex:end];
}

- (NSInteger)offsetFromPosition:(UITextPosition *)fromPosition
                     toPosition:(UITextPosition *)toPosition
{
    IndexedPosition *f = (IndexedPosition *)fromPosition;
    IndexedPosition *t = (IndexedPosition *)toPosition;
    return (t.index - f.index);
}

- (id< UITextInputDelegate >) inputDelegate {
    return inputDelegate;
}

- (void) setInputDelegate: (id <UITextInputDelegate>) delegate {
    inputDelegate = delegate;
}

- (id <UITextInputTokenizer>) tokenizer {
    return [[UITextInputStringTokenizer alloc] initWithTextInput:self];
}

- (NSWritingDirection) baseWritingDirectionForPosition: (UITextPosition *)position inDirection: (UITextStorageDirection)direction {
    return NSWritingDirectionRightToLeft;
}

- (UITextAutocorrectionType) autocorrectionType {
    return UITextAutocorrectionTypeNo;
}

- (UITextSpellCheckingType) spellCheckingType {
    return UITextSpellCheckingTypeNo;
}

- (UITextPosition *) endOfDocument {
    IndexedPosition *pos = [[IndexedPosition alloc] init];
    pos.index = [fakeText length];
    return [pos autorelease];
}


//========================================================================
// UITextInput protocol methods stubs
//
// We use only a subset of the methods in the UITextInput protocol
// to get "marked text" functionality. The methods below need to be
// implemented just to satisfy the protocol but are not used.
//========================================================================

- (void)setSelectedTextRange:(UITextRange *)range {}
- (UITextPosition *) beginningOfDocument { return nil; }

- (UITextPosition *)closestPositionToPoint:(CGPoint)point { return nil; }
- (NSArray *)selectionRectsForRange:(UITextRange *)range { return nil; }
- (UITextPosition *)closestPositionToPoint:(CGPoint)point
                               withinRange:(UITextRange *)range { return nil; }
- (UITextRange *)characterRangeAtPoint:(CGPoint)point { return nil; }

- (UITextPosition *)positionWithinRange:(UITextRange *)range
                    farthestInDirection:(UITextLayoutDirection)direction { return nil; }
- (UITextRange *)characterRangeByExtendingPosition:(UITextPosition *)position
                                       inDirection:(UITextLayoutDirection)direction { return nil; }
- (CGRect)firstRectForRange:(UITextRange *)range { return CGRectMake(0, 0, 0, 0); }
- (CGRect)caretRectForPosition:(UITextPosition *)position { return CGRectMake(0, 0, 0, 0); }

- (UITextPosition *)positionFromPosition:(UITextPosition *)position
                             inDirection:(UITextLayoutDirection)direction
                                  offset:(NSInteger)offset { return nil; }

- (NSComparisonResult)comparePosition:(UITextPosition *)position
                           toPosition:(UITextPosition *)other { return NSOrderedSame; }

- (void) setBaseWritingDirection: (NSWritingDirection)writingDirection forRange:(UITextRange *)range { }

- (void)swapBuffers
{
}

- (void)newFrame
{
    if (!dmNativeOSIsSceneActive() || dmNativeWin.iconified)
        return;

    countDown--;

    [g_ApplicationDelegate appUpdate]; // will eventually call dmNativeSwapBuffers -> swapBuffers
}

- (void) setSwapInterval: (int) interval
{
    if (interval < 1)
    {
        interval = 1;
    }
    swapInterval = interval;
    countDown = swapInterval;
}

- (void)setCurrentContext
{
}

- (NativeTouch*) touchById: (UITouch*) ref
{
    int32_t i;

    NativeTouch* freeTouch = 0x0;
    for (i=0;i!=NATIVE_MAX_TOUCH;i++)
    {
        dmNativeInput.Touch[i].Id = i;
        if (dmNativeInput.Touch[i].Reference == ref) {
            return &dmNativeInput.Touch[i];
        }

        // Save touch entry for later if we need to "alloc" one in case we don't find the current reference.
        if (freeTouch == 0x0 && dmNativeInput.Touch[i].Reference == 0x0) {
            freeTouch = &dmNativeInput.Touch[i];
        }
    }

    if (freeTouch != 0x0) {
        freeTouch->Reference = ref;
    }

    return freeTouch;
}

- (void) updateGlfwMousePos: (int32_t) x y: (int32_t) y touch: (UITouch*) touch
{
    dmNativeInput.MousePosX = x;
    dmNativeInput.MousePosY = y;
    dmNativeInput.MousePositionFromTouch = 1;
    if (@available(iOS 13.4, *)) {
        dmNativeInput.MousePositionFromTouch = touch.type != UITouchTypeIndirectPointer;
    }
}

- (void) touchStart: (NativeTouch*) dmNativet withTouch: (UITouch*) t
{
    // When a new touch starts, and there was no previous one, this will be our mouse emulation touch.
    if (dmNativeInput.MouseEmulationTouch == 0x0) {
        dmNativeInput.MouseEmulationTouch = dmNativet;
    }

    CGPoint touchLocation = [t locationInView:self];
    //CGPoint prevTouchLocation = [t previousLocationInView:self];
    CGFloat scaleFactor = self.contentScaleFactor;

    int x = touchLocation.x * scaleFactor;
    int y = touchLocation.y * scaleFactor;

    dmNativet->Phase = NATIVE_PHASE_BEGAN;
    dmNativet->X = x;
    dmNativet->Y = y;
    dmNativet->DX = 0;
    dmNativet->DY = 0;
}

- (void) touchUpdate: (NativeTouch*) dmNativet withTouch: (UITouch*) t
{
    CGPoint touchLocation = [t locationInView:self];
    CGPoint prevTouchLocation = [t previousLocationInView:self];
    CGFloat scaleFactor = self.contentScaleFactor;

    int x = touchLocation.x * scaleFactor;
    int y = touchLocation.y * scaleFactor;
    int px = prevTouchLocation.x * scaleFactor;
    int py = prevTouchLocation.y * scaleFactor;

    int prevPhase = dmNativet->Phase;
    int newPhase = t.phase;

    // If previous phase was TAPPED, we need to return early since we currently cannot buffer actions/phases.
    if (prevPhase == NATIVE_PHASE_TAPPED) {
        return;
    }

    // If this touch is currently used for mouse emulation, and it ended, unset the mouse emulation pointer.
    if (newPhase == NATIVE_PHASE_ENDED && dmNativeInput.MouseEmulationTouch == dmNativet) {
        dmNativeInput.MouseEmulationTouch = 0x0;
    }

    // This is an invalid touch order, we need to recieve a began or moved
    // phase before moving pushing any more move inputs.
    if (prevPhase == NATIVE_PHASE_ENDED && newPhase == NATIVE_PHASE_MOVED) {
        return;
    }

    dmNativet->TapCount = t.tapCount;
    dmNativet->X = x;
    dmNativet->Y = y;
    dmNativet->DX = x - px;
    dmNativet->DY = y - py;

    // If we recieved both a began and moved for the same touch during one frame/update,
    // just update the coordinates but leave the phase as began.
    if (prevPhase == NATIVE_PHASE_BEGAN && newPhase == NATIVE_PHASE_MOVED) {
        return;

    // If a touch both began and ended during one frame/update, set the phase as
    // tapped and we will send the released event during next update (see input.c).
    } else if (prevPhase == NATIVE_PHASE_BEGAN && newPhase == NATIVE_PHASE_ENDED) {
        dmNativet->Phase = NATIVE_PHASE_TAPPED;
        return;
    }

    dmNativet->Phase = t.phase;

}

- (void) fillTouchStart: (UIEvent*) event
{
    NSSet *touches = [event allTouches];

    for (UITouch *t in touches)
    {
        if (NATIVE_PHASE_BEGAN == t.phase) {
            NativeTouch* dmNativet = [self touchById: t];
            if (dmNativet == 0x0) {
                // Could not find corresponding NativeTouch.
                // Possibly due to too many touches at once,
                // we only support NATIVE_MAX_TOUCH.
                continue;
            }

            // We can't start/begin a new touch if it already has an ongoing phase (ie not idle).
            if (dmNativet->Phase != NATIVE_PHASE_IDLE) {
                continue;
            }

            [self touchStart: dmNativet withTouch: t];

            if (dmNativet == dmNativeInput.MouseEmulationTouch) {
                [self updateGlfwMousePos: dmNativet->X y: dmNativet->Y touch: t];
                dmNativeInputMouseClick( NATIVE_MOUSE_BUTTON_LEFT, NATIVE_PRESS );
            }
        }
    }
}

- (void) fillTouch: (UIEvent*) event forPhase:(UITouchPhase) phase
{
    NSSet *touches = [event allTouches];

    for (UITouch *t in touches)
    {
        if (phase == t.phase) {
            NativeTouch* dmNativet = [self touchById: t];
            if (dmNativet == 0x0) {
                // Could not find corresponding NativeTouch.
                // Possibly due to too many touches at once,
                // we only support NATIVE_MAX_TOUCH.
                continue;
            }

            // We can only update previous touches that has been initialized (began, moved etc).
            if (dmNativet->Phase == NATIVE_PHASE_IDLE) {
                dmNativet->Reference = 0x0;
                continue;
            }

            [self touchUpdate: dmNativet withTouch: t];

            if (dmNativet == dmNativeInput.MouseEmulationTouch || !dmNativeInput.MouseEmulationTouch) {
                [self updateGlfwMousePos: dmNativet->X y: dmNativet->Y touch: t];
                if ((phase == NATIVE_PHASE_ENDED || phase == NATIVE_PHASE_CANCELLED)) {
                    dmNativeInputMouseClick( NATIVE_MOUSE_BUTTON_LEFT, NATIVE_RELEASE );
                } else {
                    if (dmNativeWin.mousePosCallback) {
                        dmNativeWin.mousePosCallback(dmNativet->X, dmNativet->Y);
                    }
                }
            }
        }
    }
}

- (void)touchesMoved:(NSSet *)touches withEvent:(UIEvent *)event
{
    [self fillTouch: event forPhase: UITouchPhaseMoved];
}

- (void)touchesBegan:(NSSet *)touches withEvent:(UIEvent *)event
{
    if (self.keyboardActive && self.autoCloseKeyboard) {
        // Implicitly hide keyboard
        dmNativeShowKeyboard(0, 0, 0);
    }

    [self fillTouchStart: event];
}

- (void)touchesEnded:(NSSet *)touches withEvent:(UIEvent *)event
{
    [self fillTouch: event forPhase: UITouchPhaseEnded];
}

- (void)touchesCancelled:(NSSet *)touches withEvent:(UIEvent *)event
{
    [self fillTouch: event forPhase: UITouchPhaseCancelled];
}

- (BOOL)canBecomeFirstResponder
{
    return YES;
}

- (BOOL)hasText
{
    return YES;
}

- (void)setMarkedText:(NSString *)newMarkedText selectedRange:(NSRange)selectedRange {
    [markedText setString:newMarkedText];
    dmNativeSetMarkedText((char*)[markedText UTF8String]);
}

- (void)insertText:(NSString *)theText
{
    int length = [theText length];

    if (length == 1 && [theText characterAtIndex: 0] == 10) {
        dmNativeInputKey( NATIVE_KEY_ENTER, NATIVE_PRESS );
        self.textkeyActive = TEXT_KEY_COOLDOWN;
        return;
    }

    for(int i = 0;  i < length;  i++) {
        // Trick to "fool" dmNative. Otherwise repeated characters will be filtered due to repeat
        dmNativeInputChar( [theText characterAtIndex:i], NATIVE_RELEASE );
        dmNativeInputChar( [theText characterAtIndex:i], NATIVE_PRESS );
    }
}

- (void)deleteBackward
{
    if (markedText.length > 0)
    {
        [markedText setString:@""];
        dmNativeSetMarkedText("");
    } else {
        dmNativeInputKey( NATIVE_KEY_BACKSPACE, NATIVE_RELEASE );
        dmNativeInputKey( NATIVE_KEY_BACKSPACE, NATIVE_PRESS );
        self.textkeyActive = TEXT_KEY_COOLDOWN;
    }
}

- (void)clearMarkedText
{
    [inputDelegate textWillChange: self];
    [markedText setString: @""];
    [inputDelegate textDidChange: self];
    dmNativeSetMarkedText("");
}

- (UIKeyboardType) keyboardType
{
    return keyboardType;
}

- (void) setKeyboardType: (UIKeyboardType) type
{
    keyboardType = type;
}

- (BOOL) isSecureTextEntry
{
    return secureTextEntry;
}

- (void) setSecureTextEntry: (BOOL) secureEntry
{
    secureTextEntry = secureEntry;
}

- (UIReturnKeyType) returnKeyType
{
    return UIReturnKeyDefault;
}

- (int) getWindowWidth
{
    return backingWidth;
}

- (int) getWindowHeight
{
    return backingHeight;
}

- (void) setWindowWidth:(int)width
{
    backingWidth = width;
}

- (void) setWindowHeight:(int)height
{
    backingHeight = height;
}

- (void)startDisplayLink
{
    // Fullscreen native presentation can detach the game view while its scene
    // stays active. A replacement view still needs to drive engine callbacks.
    UIScreen* screen = self.window ? self.window.screen : g_ApplicationWindow.screen;
    if (!displayLink && screen)
    {
        displayLink = [[screen displayLinkWithTarget:self selector:@selector(newFrame)] retain];
        [self applyPreferredFrameRate];
        [displayLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSDefaultRunLoopMode];
    }
}

- (void)applyPreferredFrameRate
{
    if (!displayLink)
        return;

    if (g_PreferredFrameRate == 0)
    {
        displayLink.preferredFrameRateRange = CAFrameRateRangeDefault;
        return;
    }

    float rate = (float)g_PreferredFrameRate;
    displayLink.preferredFrameRateRange = CAFrameRateRangeMake(rate, rate, rate);
}

- (void)invalidateDisplayLink
{
    if (displayLink)
    {
        [displayLink invalidate];
        [displayLink release];
        displayLink = nil;
    }
}

- (void)didMoveToWindow
{
    [super didMoveToWindow];
    if (self.window)
    {
        [self invalidateDisplayLink];
        self.contentScaleFactor = self.window.screen.scale;
        self.layer.contentsScale = self.contentScaleFactor;
        [self startDisplayLink];
        self.safeAreaChanged = YES;
        [self setNeedsLayout];
    }
    // Detachment can be temporary. Scene disconnection and view replacement
    // explicitly invalidate the link; a modal presentation must keep it running.
}

- (void)safeAreaInsetsDidChange
{
    [super safeAreaInsetsDidChange];
    if (!_refreshingSafeArea)
    {
        self.safeAreaChanged = YES;
    }
}

- (void)setSafeAreaChanged:(BOOL)changed
{
    _safeAreaChanged = changed;
    if (changed)
    {
        _insetRefreshAttempts = 0;
    }
}

// Only schedule a follow-up when the game actually reads potentially stale insets.
// The resize listener can run while a native presentation covers the game.
- (UIEdgeInsets)readSafeAreaInsets
{
    UIEdgeInsets insets = self.safeAreaInsets;
    UIWindow* window = self.window;
    if (!window || !UIEdgeInsetsEqualToEdgeInsets(insets, window.safeAreaInsets) ||
        (_checkWindowInsetsAfterPresentation && !UIEdgeInsetsEqualToEdgeInsets(insets, _windowInsetsBeforePresentation)))
    {
        _reportedTemporaryInsets = YES;
    }

    return insets;
}

- (void)recordWindowInsetsBeforePresentation
{
    UIWindow* window = self.window;
    if (window && !_checkWindowInsetsAfterPresentation)
    {
        _insetRefreshAttempts = 0;
        _windowInsetsBeforePresentation = window.safeAreaInsets;
        _checkWindowInsetsAfterPresentation = YES;
    }
}

- (void)clearWindowInsetCheck
{
    _checkWindowInsetsAfterPresentation = NO;
    _insetReferenceWindow.hidden = YES;
    _insetReferenceWindow.windowScene = nil;
    [_insetReferenceWindow release];
    _insetReferenceWindow = nil;
}

- (void)cancelSafeAreaCheck
{
    [self clearWindowInsetCheck];
    _reportedTemporaryInsets = NO;
    _insetRefreshAttempts = 0;
}

- (BOOL)refreshWindowInsets:(UIWindow*)window
{
    // A root-initiated dismissal can leave both the window and view stale.
    // Let a second window in the same scene confirm the expected insets.
    UIWindow* reference = _insetReferenceWindow;
    if (!reference)
    {
        if (UIEdgeInsetsEqualToEdgeInsets(window.safeAreaInsets, _windowInsetsBeforePresentation))
        {
            _checkWindowInsetsAfterPresentation = NO;
            return YES;
        }

        _insetReferenceWindow = [[UIWindow alloc] initWithWindowScene:window.windowScene];
        _insetReferenceWindow.userInteractionEnabled = NO;
        _insetReferenceWindow.frame = window.frame;
        _insetReferenceWindow.windowLevel = window.windowLevel - 1;
        _insetReferenceWindow.rootViewController = [[[DMSafeAreaReferenceController alloc] init] autorelease];
        _insetReferenceWindow.hidden = NO;
        return NO;
    }

    DMSafeAreaReferenceController* controller = (DMSafeAreaReferenceController*)reference.rootViewController;
    if (!controller.appeared)
    {
        return NO;
    }

    // Only the key handoff requires focus. UIKit can restore the insets
    // asynchronously, so keep comparing with the reference without switching twice.
    if (window.windowScene == reference.windowScene &&
        UIEdgeInsetsEqualToEdgeInsets(reference.safeAreaInsets, _windowInsetsBeforePresentation) &&
        !UIEdgeInsetsEqualToEdgeInsets(window.safeAreaInsets, reference.safeAreaInsets))
    {
        if (!window.isKeyWindow || controller.requestedRefresh)
        {
            return NO;
        }

        controller.requestedRefresh = YES;
        [reference makeKeyWindow];
        if (reference.isKeyWindow && window.windowScene == reference.windowScene && !window.hidden)
        {
            [window makeKeyWindow];
        }

        if (!UIEdgeInsetsEqualToEdgeInsets(window.safeAreaInsets, _windowInsetsBeforePresentation))
        {
            return NO;
        }
    }

    [self clearWindowInsetCheck];
    return YES;
}

- (BOOL)shouldNotifySafeAreaChange
{
    if (!_safeAreaChanged && !_checkWindowInsetsAfterPresentation && !_reportedTemporaryInsets)
    {
        return NO;
    }

    UIWindow* window = self.window;
    UIViewController* controller = window.rootViewController;
    if (!window || window != g_ApplicationWindow || controller.presentedViewController)
    {
        return _safeAreaChanged;
    }

    // At launch the game window can finish rotating before its scene. A reference
    // window would still report the old orientation's insets at that point.
    if (controller.transitionCoordinator ||
        (_checkWindowInsetsAfterPresentation &&
         (window.windowScene.activationState != UISceneActivationStateForegroundActive ||
          !CGSizeEqualToSize(window.frame.size, window.windowScene.coordinateSpace.bounds.size))))
    {
        return NO;
    }

    // Only the engine's full-window view inherits the window's exact insets.
    if (self.superview != controller.viewIfLoaded ||
        !UIEdgeInsetsEqualToEdgeInsets(controller.additionalSafeAreaInsets, UIEdgeInsetsZero))
    {
        [self cancelSafeAreaCheck];
        return _safeAreaChanged;
    }

    // UIKit can settle without another safeAreaInsetsDidChange. Once the layout
    // attempts are spent, just wait for the insets to agree or for a new event.
    if (_insetRefreshAttempts == MAX_INSET_REFRESH_ATTEMPTS &&
        !UIEdgeInsetsEqualToEdgeInsets(self.safeAreaInsets, window.safeAreaInsets))
    {
        return NO;
    }

    if (!CGRectEqualToRect([self convertRect:self.bounds toView:window], window.bounds))
    {
        return _safeAreaChanged;
    }

    UIEdgeInsets before = self.safeAreaInsets;
    int width = backingWidth;
    int height = backingHeight;
    _refreshingSafeArea = YES;
    BOOL windowReady = !_checkWindowInsetsAfterPresentation || [self refreshWindowInsets:window];
    if (windowReady && !UIEdgeInsetsEqualToEdgeInsets(self.safeAreaInsets, window.safeAreaInsets))
    {
        // A nonzero change invalidates UIKit's cached view insets.
        ++_insetRefreshAttempts;
        controller.additionalSafeAreaInsets = UIEdgeInsetsMake(1, 0, 0, 0);
        [controller.view layoutIfNeeded];
        controller.additionalSafeAreaInsets = UIEdgeInsetsZero;
        [controller.view layoutIfNeeded];
    }

    _refreshingSafeArea = NO;
    BOOL resized = width != backingWidth || height != backingHeight;
    _safeAreaChanged |= resized || !UIEdgeInsetsEqualToEdgeInsets(before, self.safeAreaInsets);
    if (!windowReady)
    {
        return resized;
    }

    if (!UIEdgeInsetsEqualToEdgeInsets(self.safeAreaInsets, window.safeAreaInsets))
    {
        // Defer inset-only notifications, but deliver real drawable resizes now.
        _reportedTemporaryInsets = YES;
        if (_insetRefreshAttempts < MAX_INSET_REFRESH_ATTEMPTS)
        {
            [controller.view setNeedsLayout];
        }

        return resized;
    }

    _insetRefreshAttempts = 0;
    _safeAreaChanged |= _reportedTemporaryInsets;
    _reportedTemporaryInsets = NO;
    return _safeAreaChanged;
}

- (void)dealloc
{
    [self invalidateDisplayLink];
    [self teardownView];
    [_insetReferenceWindow release];
    [_markedTextStyle release];

    [super dealloc];
}

@end


//========================================================================
// Reset keyboard input state (clears marked text)
//========================================================================

void dmNativeResetKeyboard( void )
{
    BaseView* view = (BaseView*) dmNativeWin.view;
    [view clearMarkedText];
}

//========================================================================
// Get physical accelerometer
//========================================================================

int dmNativeOSGetAcceleration(float* x, float* y, float* z)
{
    if (g_AccelerometerEnabled) {
        CMAccelerometerData* data = g_MotionManager.accelerometerData;
        if (data) {
            dmNativeInput.AccX = data.acceleration.x;
            dmNativeInput.AccY = data.acceleration.y;
            dmNativeInput.AccZ = data.acceleration.z;
        }
        *x = dmNativeInput.AccX;
        *y = dmNativeInput.AccY;
        *z = dmNativeInput.AccZ;
    }
    return g_AccelerometerEnabled;
}

void dmNativeAccelerometerEnable()
{
    if (!g_MotionManager)
        g_MotionManager = [[CMMotionManager alloc] init];

    if (g_MotionManager.accelerometerAvailable) {
        g_MotionManager.accelerometerUpdateInterval = g_AccelerometerFrequency;
        [g_MotionManager startAccelerometerUpdates];
    }
    g_AccelerometerEnabled = 1;
}

//========================================================================
// Keyboard
//========================================================================

void dmNativeShowKeyboard( int show, int type, int auto_close )
{
    BaseView* view = (BaseView*) dmNativeWin.view;
    view.secureTextEntry = NO;
    switch (type) {
        case NATIVE_KEYBOARD_DEFAULT:
            view.keyboardType = UIKeyboardTypeDefault;
            break;
        case NATIVE_KEYBOARD_NUMBER_PAD:
            view.keyboardType = UIKeyboardTypeNumberPad;
            break;
        case NATIVE_KEYBOARD_EMAIL:
            view.keyboardType = UIKeyboardTypeEmailAddress;
            break;
        case NATIVE_KEYBOARD_PASSWORD:
            view.secureTextEntry = YES;
            view.keyboardType = UIKeyboardTypeDefault;
            break;
        default:
            view.keyboardType = UIKeyboardTypeDefault;
    }
    view.autoCloseKeyboard = auto_close;
    if (show) {
        view.keyboardActive = YES;
        [dmNativeWin.view becomeFirstResponder];
    } else {
        view.keyboardActive = NO;
        [dmNativeWin.view resignFirstResponder];
    }
    // check if there are any active special keys and immediately release
    // them when the keyboard is manipulated
    if (view.textkeyActive > 0) {
        dmNativeInputKey( NATIVE_KEY_BACKSPACE, NATIVE_RELEASE );
        dmNativeInputKey( NATIVE_KEY_ENTER, NATIVE_RELEASE );
        view.textkeyActive = 0;
    }
}


//========================================================================
// Poll for new window and input events
//========================================================================

void dmNativeOSPollEvents( void )
{
    BaseView* view = (BaseView*) dmNativeWin.view;
    if ([view shouldNotifySafeAreaChange] && dmNativeWin.windowSizeCallback)
    {
        int width = [view getWindowWidth];
        int height = [view getWindowHeight];
        if (width > 0 && height > 0)
        {
            // Insets or reserved regions can change while the window size stays the same.
            view.safeAreaChanged = NO;
            dmNativeWin.windowSizeCallback(width, height);
        }
    }
    if (view.keyboardActive > 0) {
        view.textkeyActive--;
        if (view.textkeyActive == 0) {
            dmNativeInputKey( NATIVE_KEY_BACKSPACE, NATIVE_RELEASE );
            dmNativeInputKey( NATIVE_KEY_ENTER, NATIVE_RELEASE );
        }
    }
}

int dmNativeOSGetWindowRefreshRate( void )
{
    UIWindow* window = (UIWindow*) dmNativeWin.window;
    UIScreen* screen = window ? window.screen : g_ApplicationWindow.screen;
    if (!screen)
        return 0;

    int rate = (int)screen.maximumFramesPerSecond;
    // iPhone limits display links to 60 Hz unless the app opts out in its Info.plist
    if (rate > 60 && [UIDevice currentDevice].userInterfaceIdiom == UIUserInterfaceIdiomPhone)
    {
        NSNumber* disable_limit = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CADisableMinimumFrameDurationOnPhone"];
        if (![disable_limit boolValue])
            rate = 60;
    }
    return rate;
}

void dmNativeSetiOSPreferredFrameRate(int frame_rate)
{
    g_PreferredFrameRate = frame_rate > 0 ? frame_rate : 0;
    [(BaseView*) dmNativeWin.view applyPreferredFrameRate];
}
