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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <platform/platform_app.h>
#include <platform/platform_window_ios.h>
#import <OpenGLES/EAGLDrawable.h>
#import <objc/runtime.h>
#import "AppDelegate.h"
#import "EAGLView.h"
#import "MetalView.h"
#import "SceneDelegate.h"
#import "ViewController.h"

extern AppDelegate* g_ApplicationDelegate;
static unsigned int g_UpdateCount;
static BOOL g_TestsStarted;
static BOOL g_DismissOnUpdate;
static UISceneConnectionOptions* g_ConnectionOptions;
static unsigned int g_ExtensionConfigurations;
static unsigned int g_WillLaunchCount;
static unsigned int g_DidLaunchCount;
static unsigned int g_LegacyLaunchCount;
static BOOL g_WillLaunchHasOptions;
static BOOL g_DidLaunchHasOptions;
static unsigned int g_ReleasedObjects;

@interface ReleaseObserver : NSObject
@end

@interface UnsupportedSceneOrientationObserver : NSObject <UIWindowSceneDelegate>
{
@public
    unsigned int m_QueryCount;
}
@end

@implementation UnsupportedSceneOrientationObserver
- (UIInterfaceOrientationMask)supportedInterfaceOrientationsForWindowScene:(UIWindowScene*)scene
{
    ++m_QueryCount;
    return UIInterfaceOrientationMaskLandscapeLeft;
}
@end

@interface ApplicationOrientationObserver : NSObject <UIApplicationDelegate>
{
@public
    UIInterfaceOrientationMask m_Orientations;
    unsigned int m_QueryCount;
    UIWindow* m_LastWindow;
    BOOL m_UseRootPolicy;
}
@end

@implementation ApplicationOrientationObserver
- (UIInterfaceOrientationMask)application:(UIApplication*)application supportedInterfaceOrientationsForWindow:(UIWindow*)window
{
    ++m_QueryCount;
    m_LastWindow = window;
    if (m_UseRootPolicy)
        return window.rootViewController.supportedInterfaceOrientations;
    return m_Orientations;
}
@end

@interface WindowOrientationObserver : ApplicationOrientationObserver
{
@public
    UIWindow* m_PortraitWindow;
}
@end

@implementation WindowOrientationObserver
- (UIInterfaceOrientationMask)application:(UIApplication*)application supportedInterfaceOrientationsForWindow:(UIWindow*)window
{
    ++m_QueryCount;
    m_LastWindow = window;
    return window == m_PortraitWindow ? UIInterfaceOrientationMaskPortrait : UIInterfaceOrientationMaskLandscape;
}
@end

@implementation ReleaseObserver
- (void)dealloc
{
    ++g_ReleasedObjects;
    [super dealloc];
}
@end

static void SetObservedMarkedTextStyle(BaseView* view)
{
    ReleaseObserver* observer = [[ReleaseObserver alloc] init];
    NSDictionary* style = [[NSDictionary alloc] initWithObjectsAndKeys:observer, @"test", nil];
    view.markedTextStyle = style;
    [style release];
    [observer release];
}

@interface AppearanceObserver : UIViewController
{
@public
    unsigned int m_AppearanceCount;
    unsigned int m_DisappearanceCount;
}
@end

@implementation AppearanceObserver
- (void)viewDidAppear:(BOOL)animated
{
    [super viewDidAppear:animated];
    ++m_AppearanceCount;
}
- (void)viewDidDisappear:(BOOL)animated
{
    [super viewDidDisappear:animated];
    ++m_DisappearanceCount;
}
@end

@interface SceneConnectionObserver : NSObject <UISceneDelegate, UIApplicationDelegate>
@end

@implementation SceneConnectionObserver
- (BOOL)application:(UIApplication*)application willFinishLaunchingWithOptions:(NSDictionary*)options
{
    ++g_WillLaunchCount;
    g_WillLaunchHasOptions = options != nil;
    return NO;
}
- (BOOL)application:(UIApplication*)application didFinishLaunchingWithOptions:(NSDictionary*)options
{
    ++g_DidLaunchCount;
    g_DidLaunchHasOptions = options != nil;
    return NO;
}
- (void)applicationDidFinishLaunching:(UIApplication*)application
{
    ++g_LegacyLaunchCount;
}
- (void)scene:(UIScene*)scene willConnectToSession:(UISceneSession*)session options:(UISceneConnectionOptions*)options
{
    if (!g_ConnectionOptions)
        g_ConnectionOptions = [options retain];
}
- (UISceneConfiguration*)application:(UIApplication*)application configurationForConnectingSceneSession:(UISceneSession*)session options:(UISceneConnectionOptions*)options
{
    ++g_ExtensionConfigurations;
    return nil;
}
@end

static BOOL WaitUntil(BOOL (^condition)(void))
{
    NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:2.0];
    while (!condition() && [deadline timeIntervalSinceNow] > 0)
        [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    return condition();
}

class iOSSceneApplication : public jc_test_base_class
{
public:
    UIWindowScene* m_Scene;
    DefoldSceneDelegate* m_Delegate;
    ViewController* m_Controller;

    void SetUp()
    {
        UIWindow* window = (UIWindow*)dmPlatform::GetiOSUIWindow();
        m_Scene = [window.windowScene retain];
        m_Delegate = [(DefoldSceneDelegate*)m_Scene.delegate retain];
        m_Controller = g_ApplicationDelegate.viewController;
    }

    void TearDown()
    {
        g_DismissOnUpdate = NO;
        if (!dmPlatform::GetiOSUIWindow())
        {
            [m_Delegate scene:m_Scene willConnectToSession:m_Scene.session options:g_ConnectionOptions];
            [m_Delegate sceneDidBecomeActive:m_Scene];
        }
        [m_Controller dismissViewControllerAnimated:NO completion:nil];
        [m_Delegate release];
        [m_Scene release];
    }
};

static void CheckOrientationRequests(UIWindowScene* scene, UIInterfaceOrientationMask mask)
{
    if (@available(iOS 16.0, *))
    {
        UIInterfaceOrientationMask requests[] = {mask, UIInterfaceOrientationMaskPortrait, UIInterfaceOrientationMaskLandscape};
        for (unsigned int i = 0; i < sizeof(requests) / sizeof(requests[0]); ++i)
        {
            UIInterfaceOrientationMask requested = requests[i];
            BOOL supported = (mask & requested) != 0;
            __block BOOL rejected = NO;
            UIWindowSceneGeometryPreferencesIOS* preferences = [[[UIWindowSceneGeometryPreferencesIOS alloc] initWithInterfaceOrientations:requested] autorelease];
            [scene requestGeometryUpdateWithPreferences:preferences errorHandler:^(NSError* error) {
                rejected = YES;
            }];
            EXPECT_TRUE(WaitUntil(^BOOL {
                return rejected || (requested & (1 << scene.effectiveGeometry.interfaceOrientation)) != 0;
            }));
            EXPECT_EQ(!supported, rejected);
            EXPECT_NE(0U, mask & (1 << scene.effectiveGeometry.interfaceOrientation));
        }
    }
    else
    {
        // Mark the test skipped instead of reporting untested geometry requests
        // as passing. Returning from this helper lets callers clean up delegates
        // and presented controllers; mask-only tests still run on iOS 15.
        printf("Skipping programmatic orientation requests: requires iOS 16 or later.\n");
        SKIP();
    }
}

static void CheckFullscreenOrientationPolicy(UIWindowScene* scene, ViewController* controller, UIInterfaceOrientationMask mask)
{
    UIViewController* modal = [[[UIViewController alloc] init] autorelease];
    modal.modalPresentationStyle = UIModalPresentationFullScreen;
    __block BOOL presented = NO;
    [controller presentViewController:modal animated:NO completion:^{ presented = YES; }];
    EXPECT_TRUE(WaitUntil(^BOOL { return presented; }));
    CheckOrientationRequests(scene, mask);
    __block BOOL dismissed = NO;
    [controller dismissViewControllerAnimated:NO completion:^{ dismissed = YES; }];
    EXPECT_TRUE(WaitUntil(^BOOL { return dismissed; }));
}

static UIInterfaceOrientationMask GetExpectedBundleOrientations(void)
{
#if defined(DM_TEST_IOS_ORIENTATION_PORTRAIT)
    return [UIDevice currentDevice].userInterfaceIdiom == UIUserInterfaceIdiomPad
        ? UIInterfaceOrientationMaskPortrait | UIInterfaceOrientationMaskPortraitUpsideDown : UIInterfaceOrientationMaskPortrait;
#elif defined(DM_TEST_IOS_ORIENTATION_LANDSCAPE)
    return UIInterfaceOrientationMaskLandscape;
#else
    return [UIDevice currentDevice].userInterfaceIdiom == UIUserInterfaceIdiomPad
        ? UIInterfaceOrientationMaskAll : UIInterfaceOrientationMaskAllButUpsideDown;
#endif
}

// UIKit must apply the bundle's policy at launch, before any extension override
// or geometry request. CMake runs default, portrait-only and landscape-only bundles.
TEST_F(iOSSceneApplication, InitialOrientationPolicy)
{
    UIInterfaceOrientationMask mask = GetExpectedBundleOrientations();
    EXPECT_EQ(mask, m_Controller.supportedInterfaceOrientations);
    if (@available(iOS 27.0, *))
        EXPECT_EQ(mask, [m_Delegate supportedInterfaceOrientationsForWindowScene:m_Scene]);
    // The first engine update can precede UIKit's initial orientation transition.
    EXPECT_TRUE(WaitUntil(^BOOL { return (mask & (1 << m_Scene.interfaceOrientation)) != 0; }));
}

// Without extension overrides, the bundle's policy must also constrain modals.
// All three CMake bundle variants verify the policy through UIKit.
TEST_F(iOSSceneApplication, BundlePolicyDuringFullscreenPresentation)
{
    UIInterfaceOrientationMask mask = GetExpectedBundleOrientations();
    CheckOrientationRequests(m_Scene, mask);
    CheckFullscreenOrientationPolicy(m_Scene, m_Controller, mask);
}

#if defined(DM_TEST_IOS_ORIENTATION_LANDSCAPE)
@interface PortraitOverlay : UIViewController
@end

@implementation PortraitOverlay
- (UIInterfaceOrientationMask)supportedInterfaceOrientations
{
    return UIInterfaceOrientationMaskPortrait;
}

- (BOOL)shouldAutorotate
{
    return NO;
}

@end

static BOOL PresentOverlay(UIViewController* presenter, UIViewController* overlay)
{
    overlay.modalPresentationStyle = UIModalPresentationOverFullScreen;
    __block BOOL presented = NO;
    [presenter presentViewController:overlay animated:YES completion:^{ presented = YES; }];
    return WaitUntil(^BOOL { return presented; });
}

static BOOL DismissOverlay(UIViewController* overlay)
{
    __block BOOL dismissed = NO;
    [overlay dismissViewControllerAnimated:YES completion:^{ dismissed = YES; }];
    return WaitUntil(^BOOL { return dismissed; });
}

static BOOL PresentAndDismissPortraitOverlay(UIViewController* presenter)
{
    PortraitOverlay* overlay = [[[PortraitOverlay alloc] init] autorelease];
    return PresentOverlay(presenter, overlay) && DismissOverlay(overlay);
}

static BOOL HasLandscapeSafeArea(ViewController* controller, UIWindow* window)
{
    BaseView* view = controller.baseView;
    return view.window == window && UIInterfaceOrientationIsLandscape(window.windowScene.interfaceOrientation) &&
           !controller.presentedViewController && !controller.transitionCoordinator &&
           UIEdgeInsetsEqualToEdgeInsets(controller.view.safeAreaInsets, window.safeAreaInsets) &&
           UIEdgeInsetsEqualToEdgeInsets(view.safeAreaInsets, window.safeAreaInsets);
}

static BOOL WaitForRestoredSafeArea(ViewController* controller, UIWindow* window, UIEdgeInsets expected)
{
    return WaitUntil(^BOOL {
        return HasLandscapeSafeArea(controller, window) && UIEdgeInsetsEqualToEdgeInsets(window.safeAreaInsets, expected);
    });
}

// A portrait overlay can leave UIKit's views in portrait even after the
// landscape window recovers. Check the actual insets, including a second dismissal.
TEST_F(iOSSceneApplication, SafeAreaAfterPortraitDismissal)
{
    UIWindow* window = m_Delegate.window;
    ASSERT_TRUE(WaitUntil(^BOOL { return HasLandscapeSafeArea(m_Controller, window); }));
    UIEdgeInsets expected = window.safeAreaInsets;
    for (int i = 0; i < 2; ++i)
    {
        ASSERT_TRUE(PresentAndDismissPortraitOverlay(m_Controller));
        ASSERT_TRUE(WaitForRestoredSafeArea(m_Controller, window, expected));
        EXPECT_TRUE(UIEdgeInsetsEqualToEdgeInsets(m_Controller.additionalSafeAreaInsets, UIEdgeInsetsZero));
        EXPECT_TRUE(window.isKeyWindow);
    }
}

// An ad can stay onscreen after its portrait store page closes. The game must
// recover its landscape safe area when the ad itself is dismissed.
TEST_F(iOSSceneApplication, SafeAreaAfterNestedPortraitDismissal)
{
    UIWindow* window = m_Delegate.window;
    ASSERT_TRUE(WaitUntil(^BOOL { return HasLandscapeSafeArea(m_Controller, window); }));
    UIEdgeInsets expected = window.safeAreaInsets;

    UIViewController* host = [[[UIViewController alloc] init] autorelease];
    ASSERT_TRUE(PresentOverlay(m_Controller, host));
    ASSERT_TRUE(PresentAndDismissPortraitOverlay(host));

    // Give the display link a frame to process the inner dismissal while the ad is still up.
    unsigned int before = g_UpdateCount;
    ASSERT_TRUE(WaitUntil(^BOOL {
        return !host.transitionCoordinator && !host.presentedViewController && g_UpdateCount > before;
    }));
    ASSERT_TRUE(m_Controller.presentedViewController == host);

    ASSERT_TRUE(DismissOverlay(host));
    ASSERT_TRUE(WaitForRestoredSafeArea(m_Controller, window, expected));
    EXPECT_TRUE(UIEdgeInsetsEqualToEdgeInsets(m_Controller.additionalSafeAreaInsets, UIEdgeInsetsZero));
    EXPECT_TRUE(window.isKeyWindow);
}

// A renderer replacement in the dismissal completion must keep the inset
// check scheduled for the next frame, even though the overlay is already gone.
TEST_F(iOSSceneApplication, SafeAreaAfterViewReplacementOnDismissal)
{
    UIWindow* window = m_Delegate.window;
    ASSERT_TRUE(WaitUntil(^BOOL { return HasLandscapeSafeArea(m_Controller, window); }));
    UIEdgeInsets expected = window.safeAreaInsets;
    PortraitOverlay* overlay = [[[PortraitOverlay alloc] init] autorelease];
    ASSERT_TRUE(PresentOverlay(m_Controller, overlay));

    ViewController* controller = m_Controller;
    BaseView* previous = [[controller.baseView retain] autorelease];
    __block BOOL dismissed = NO;
    [overlay dismissViewControllerAnimated:YES completion:^{
        [controller createView:YES];
        dismissed = YES;
    }];
    ASSERT_TRUE(WaitUntil(^BOOL { return dismissed; }));
    ASSERT_NE((void*)previous, (void*)controller.baseView);
    ASSERT_TRUE(WaitForRestoredSafeArea(controller, window, expected));
}

// A banner can reserve part of the screen through the root controller.
// Dismissing an overlay must leave those extension-owned margins alone.
TEST_F(iOSSceneApplication, PreserveAdditionalInsetsAfterDismissal)
{
    UIEdgeInsets banner = UIEdgeInsetsMake(0, 0, 50, 0);
    m_Controller.additionalSafeAreaInsets = banner;
    [m_Controller.view layoutIfNeeded];
    EXPECT_TRUE(PresentAndDismissPortraitOverlay(m_Controller));
    unsigned int before = g_UpdateCount;
    EXPECT_TRUE(WaitUntil(^BOOL { return !m_Controller.transitionCoordinator && g_UpdateCount > before; }));
    EXPECT_TRUE(UIEdgeInsetsEqualToEdgeInsets(m_Controller.additionalSafeAreaInsets, banner));
    m_Controller.additionalSafeAreaInsets = UIEdgeInsetsZero;
    [m_Controller.view layoutIfNeeded];
}
#endif

// The last valid legacy result must override the bundle on iOS 27 and earlier;
// invalid masks and recursive queries must fall back without combining masks.
TEST_F(iOSSceneApplication, ApplicationOrientationPrecedence)
{
    UIApplication* application = [UIApplication sharedApplication];
    ASSERT_TRUE([application.delegate respondsToSelector:@selector(application:supportedInterfaceOrientationsForWindow:)]);
    UIWindow* window = (UIWindow*)dmPlatform::GetiOSUIWindow();
    UIInterfaceOrientationMask fallback = GetExpectedBundleOrientations();
    ApplicationOrientationObserver* first = [[ApplicationOrientationObserver alloc] init];
    ApplicationOrientationObserver* second = [[ApplicationOrientationObserver alloc] init];
    first->m_Orientations = UIInterfaceOrientationMaskLandscape;
    second->m_Orientations = UIInterfaceOrientationMaskPortrait;
    dmPlatform::RegisteriOSApplicationDelegate(first);
    dmPlatform::RegisteriOSApplicationDelegate(second);
    EXPECT_EQ(UIInterfaceOrientationMaskPortrait, [application.delegate application:application supportedInterfaceOrientationsForWindow:window]);
    EXPECT_EQ(UIInterfaceOrientationMaskPortrait, m_Controller.supportedInterfaceOrientations);
    EXPECT_EQ((void*)window, (void*)second->m_LastWindow);
    if (@available(iOS 27.0, *))
        EXPECT_EQ(UIInterfaceOrientationMaskPortrait, [m_Delegate supportedInterfaceOrientationsForWindowScene:m_Scene]);
    second->m_Orientations = (UIInterfaceOrientationMask)(UIInterfaceOrientationMaskPortrait | 1);
    EXPECT_EQ(UIInterfaceOrientationMaskLandscape, [application.delegate application:application supportedInterfaceOrientationsForWindow:window]);
    first->m_UseRootPolicy = YES;
    EXPECT_EQ(fallback, [application.delegate application:application supportedInterfaceOrientationsForWindow:window]);
    EXPECT_EQ(fallback, m_Controller.supportedInterfaceOrientations);
    first->m_UseRootPolicy = NO;
    first->m_Orientations = 0;
    EXPECT_EQ(fallback, [application.delegate application:application supportedInterfaceOrientationsForWindow:window]);
    dmPlatform::UnregisteriOSApplicationDelegate(second);
    dmPlatform::UnregisteriOSApplicationDelegate(first);
    EXPECT_EQ(fallback, [application.delegate application:application supportedInterfaceOrientationsForWindow:window]);
    [second release];
    [first release];
}

// Legacy extensions must still rotate the real scene and native modals on iOS 27,
// even when their requested orientation differs from the bundle's fixed policy.
TEST_F(iOSSceneApplication, LegacyOrientationDuringFullscreenPresentation)
{
    ApplicationOrientationObserver* observer = [[ApplicationOrientationObserver alloc] init];
    observer->m_Orientations = (GetExpectedBundleOrientations() & UIInterfaceOrientationMaskPortrait) != 0
        ? UIInterfaceOrientationMaskLandscape : UIInterfaceOrientationMaskPortrait;
    dmPlatform::RegisteriOSApplicationDelegate(observer);
    if (@available(iOS 16.0, *))
        [m_Controller setNeedsUpdateOfSupportedInterfaceOrientations];
    else
        [UIViewController attemptRotationToDeviceOrientation];
    EXPECT_EQ(observer->m_Orientations, m_Controller.supportedInterfaceOrientations);
    CheckOrientationRequests(m_Scene, observer->m_Orientations);
    CheckFullscreenOrientationPolicy(m_Scene, m_Controller, observer->m_Orientations);
    EXPECT_GT(observer->m_QueryCount, 0U);
    dmPlatform::UnregisteriOSApplicationDelegate(observer);
    // Restore UIKit's cached policy after removing the legacy override.
    if (@available(iOS 16.0, *))
        [m_Controller setNeedsUpdateOfSupportedInterfaceOrientations];
    else
        [UIViewController attemptRotationToDeviceOrientation];
    EXPECT_EQ(GetExpectedBundleOrientations(), m_Controller.supportedInterfaceOrientations);
    [observer release];
}

// Scene observers must not override or receive queries for the engine-owned
// orientation policy, even when they implement UIKit's optional method.
TEST_F(iOSSceneApplication, SceneOrientationOverridesNotForwarded)
{
    UIApplication* application = [UIApplication sharedApplication];
    UIWindow* window = (UIWindow*)dmPlatform::GetiOSUIWindow();
    UIInterfaceOrientationMask fallback = GetExpectedBundleOrientations();
    UnsupportedSceneOrientationObserver* observer = [[UnsupportedSceneOrientationObserver alloc] init];
    dmPlatform::RegisteriOSSceneDelegate(observer);
    EXPECT_EQ(fallback, m_Controller.supportedInterfaceOrientations);
    EXPECT_EQ(fallback, [application.delegate application:application supportedInterfaceOrientationsForWindow:window]);
    if (@available(iOS 27.0, *))
        EXPECT_EQ(fallback, [m_Delegate supportedInterfaceOrientationsForWindowScene:m_Scene]);
    CheckOrientationRequests(m_Scene, fallback);
    dmPlatform::UnregisteriOSSceneDelegate(observer);
    EXPECT_EQ(0U, observer->m_QueryCount);
    [observer release];
}

// Legacy orientation queries must preserve UIKit's window argument, including
// secondary windows and nil, instead of substituting the game's window.
TEST_F(iOSSceneApplication, ApplicationOrientationWindow)
{
    UIApplication* application = [UIApplication sharedApplication];
    UIWindow* secondaryWindow = [[UIWindow alloc] initWithWindowScene:m_Scene];
    WindowOrientationObserver* observer = [[WindowOrientationObserver alloc] init];
    observer->m_PortraitWindow = secondaryWindow;
    dmPlatform::RegisteriOSApplicationDelegate(observer);

    UIWindow* windows[] = {(UIWindow*)dmPlatform::GetiOSUIWindow(), secondaryWindow, nil};
    UIInterfaceOrientationMask masks[] = {UIInterfaceOrientationMaskLandscape, UIInterfaceOrientationMaskPortrait, UIInterfaceOrientationMaskLandscape};
    for (unsigned int i = 0; i < sizeof(windows) / sizeof(windows[0]); ++i)
    {
        UIInterfaceOrientationMask mask = [application.delegate application:application supportedInterfaceOrientationsForWindow:windows[i]];
        EXPECT_EQ(masks[i], mask);
        EXPECT_EQ((void*)windows[i], (void*)observer->m_LastWindow);
    }

    dmPlatform::UnregisteriOSApplicationDelegate(observer);
    [observer release];
    [secondaryWindow release];
}

// A full-screen modal detaches the root view. Window-dependent legacy delegates
// must still receive the game window when the root controller queries its policy.
TEST_F(iOSSceneApplication, LegacyOrientationWindowDuringFullscreenPresentation)
{
    UIApplication* application = [UIApplication sharedApplication];
    UIWindow* window = (UIWindow*)dmPlatform::GetiOSUIWindow();
    WindowOrientationObserver* observer = [[WindowOrientationObserver alloc] init];
    observer->m_PortraitWindow = window;
    dmPlatform::RegisteriOSApplicationDelegate(observer);
    EXPECT_EQ(UIInterfaceOrientationMaskPortrait, m_Controller.supportedInterfaceOrientations);

    UIViewController* modal = [[[UIViewController alloc] init] autorelease];
    modal.modalPresentationStyle = UIModalPresentationFullScreen;
    __block BOOL presented = NO;
    [m_Controller presentViewController:modal animated:NO completion:^{ presented = YES; }];
    EXPECT_TRUE(WaitUntil(^BOOL { return presented; }));
    EXPECT_EQ((void*)nil, (void*)m_Controller.viewIfLoaded.window);

    EXPECT_EQ(UIInterfaceOrientationMaskPortrait, m_Controller.supportedInterfaceOrientations);
    EXPECT_EQ((void*)window, (void*)observer->m_LastWindow);
    EXPECT_EQ(UIInterfaceOrientationMaskPortrait, [application.delegate application:application supportedInterfaceOrientationsForWindow:window]);
    if (@available(iOS 27.0, *))
        EXPECT_EQ(UIInterfaceOrientationMaskPortrait, [m_Delegate supportedInterfaceOrientationsForWindowScene:m_Scene]);

    __block BOOL dismissed = NO;
    [m_Controller dismissViewControllerAnimated:NO completion:^{ dismissed = YES; }];
    EXPECT_TRUE(WaitUntil(^BOOL { return dismissed; }));
    EXPECT_EQ((void*)window, (void*)m_Controller.viewIfLoaded.window);
    EXPECT_EQ(UIInterfaceOrientationMaskPortrait, m_Controller.supportedInterfaceOrientations);
    dmPlatform::UnregisteriOSApplicationDelegate(observer);
    EXPECT_EQ(GetExpectedBundleOrientations(), m_Controller.supportedInterfaceOrientations);
    [observer release];
}

// Real UIKit startup must deliver each modern launch callback once, with nil
// options, and never synthesize the legacy applicationDidFinishLaunching: callback.
TEST_F(iOSSceneApplication, ApplicationLaunchWithoutLegacyBridge)
{
    ASSERT_TRUE([[UIApplication sharedApplication].delegate isKindOfClass:[AppDelegateProxy class]]);
    ASSERT_EQ(1U, g_WillLaunchCount);
    ASSERT_EQ(1U, g_DidLaunchCount);
    ASSERT_FALSE(g_WillLaunchHasOptions);
    ASSERT_FALSE(g_DidLaunchHasOptions);
    ASSERT_EQ(0U, g_LegacyLaunchCount);
}

#if defined(DM_TEST_IOS_PRODUCTION_MANIFEST)
// Use the production launch screen and full-screen setting to keep fixed iPad
// games out of multitasking, while the broad iPhone mask avoids Duo letterboxing.
TEST_F(iOSSceneApplication, ProductionManifestConfiguration)
{
    NSBundle* bundle = [NSBundle mainBundle];
    // NSBundle resolves device-qualified keys; read the file to check both idioms.
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:[bundle.bundlePath stringByAppendingPathComponent:@"Info.plist"]];
    NSArray* phoneOrientations = @[@"UIInterfaceOrientationPortrait", @"UIInterfaceOrientationLandscapeLeft", @"UIInterfaceOrientationLandscapeRight"];
    NSArray* padOrientations = @[@"UIInterfaceOrientationPortrait", @"UIInterfaceOrientationPortraitUpsideDown",
                                 @"UIInterfaceOrientationLandscapeLeft", @"UIInterfaceOrientationLandscapeRight"];
    EXPECT_TRUE([info[@"UIRequiresFullScreen"] boolValue]);
    EXPECT_TRUE([info[@"UISupportedInterfaceOrientations"] isEqualToArray:phoneOrientations]);
    EXPECT_TRUE([info[@"UISupportedInterfaceOrientations~ipad"] isEqualToArray:padOrientations]);
    NSString* launchScreen = info[@"UILaunchStoryboardName"];
    EXPECT_TRUE([launchScreen isEqualToString:@"LaunchScreen"]);
    EXPECT_NE((void*)nil, (void*)[bundle pathForResource:launchScreen ofType:@"storyboardc"]);
    NSArray* configurations = info[@"UIApplicationSceneManifest"][@"UISceneConfigurations"][@"UIWindowSceneSessionRoleApplication"];
    ASSERT_EQ(1U, configurations.count);
    EXPECT_TRUE([configurations[0][@"UISceneDelegateClassName"] isEqualToString:@"DefoldSceneDelegate"]);
    EXPECT_TRUE([m_Scene.delegate isKindOfClass:[DefoldSceneDelegate class]]);
    EXPECT_GT(g_UpdateCount, 0U);
}
#else
// A manifest without UISceneConfigurations must start the engine through the
// initial application delegate, before the launch callback installs its proxy.
TEST_F(iOSSceneApplication, ProgrammaticSceneStartup)
{
    NSDictionary* manifest = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"UIApplicationSceneManifest"];
    ASSERT_NE((void*)nil, (void*)manifest);
    ASSERT_EQ((void*)nil, (void*)manifest[@"UISceneConfigurations"]);
    ASSERT_TRUE([AppDelegate instancesRespondToSelector:@selector(application:configurationForConnectingSceneSession:options:)]);
    ASSERT_TRUE([m_Scene.delegate isKindOfClass:[DefoldSceneDelegate class]]);
    ASSERT_EQ((void*)m_Controller, (void*)((UIWindow*)dmPlatform::GetiOSUIWindow()).rootViewController);
    ASSERT_GT(g_UpdateCount, 0U);
    UIApplication* application = [UIApplication sharedApplication];
    UISceneConfiguration* configuration = [application.delegate application:application configurationForConnectingSceneSession:m_Scene.session options:g_ConnectionOptions];
    ASSERT_EQ((void*)[DefoldSceneDelegate class], (void*)configuration.delegateClass);
    ASSERT_EQ(0U, g_ExtensionConfigurations);
}
#endif

// An extension may use tag 999 after startup. Frame updates must not mistake
// its view for the engine's launch placeholder and remove it from the window.
TEST_F(iOSSceneApplication, ExtensionViewWithLaunchTagSurvivesUpdates)
{
    UIWindow* window = (UIWindow*)dmPlatform::GetiOSUIWindow();
    UIView* container = [[[UIView alloc] initWithFrame:window.bounds] autorelease];
    UIView* extensionView = [[[UIView alloc] initWithFrame:container.bounds] autorelease];
    extensionView.tag = 999;
    [container addSubview:extensionView];
    [window addSubview:container];
    unsigned int before = g_UpdateCount;
    EXPECT_TRUE(WaitUntil(^BOOL { return g_UpdateCount > before + 2; }));
    EXPECT_EQ((void*)container, (void*)extensionView.superview);
    [container removeFromSuperview];
}

// Launch cleanup must remove the retained placeholder even without its old tag,
// while preserving an extension view with tag 999 during the same frame.
TEST_F(iOSSceneApplication, LaunchCleanupRemovesOnlyPlaceholder)
{
    UIWindow* window = (UIWindow*)dmPlatform::GetiOSUIWindow();
    UIView* extensionView = [[[UIView alloc] initWithFrame:window.bounds] autorelease];
    extensionView.tag = 999;
    [window addSubview:extensionView];
    UIView* placeholder = [[[UIView alloc] initWithFrame:window.bounds] autorelease];
    m_Delegate.launchScreenView = placeholder;
    [window addSubview:placeholder];
    unsigned int before = g_UpdateCount;
    EXPECT_TRUE(WaitUntil(^BOOL { return g_UpdateCount > before + 2; }));
    EXPECT_EQ((void*)nil, (void*)placeholder.superview);
    EXPECT_EQ((void*)nil, (void*)m_Delegate.launchScreenView);
    EXPECT_EQ((void*)window, (void*)extensionView.superview);
    [placeholder removeFromSuperview];
    m_Delegate.launchScreenView = nil;
    [extensionView removeFromSuperview];
}

// Disconnecting before the first frame must clear the old placeholder; cleanup
// must still remove a new placeholder after reconnecting the retained engine,
// with completed disappearance and appearance callbacks between connections.
TEST_F(iOSSceneApplication, LaunchCleanupAfterReconnect)
{
    AppearanceObserver* observer = [[[AppearanceObserver alloc] init] autorelease];
    [m_Controller addChildViewController:observer];
    [m_Controller.view addSubview:observer.view];
    [observer didMoveToParentViewController:m_Controller];
    EXPECT_TRUE(WaitUntil(^BOOL { return observer->m_AppearanceCount == 1; }));

    UIWindow* window = (UIWindow*)dmPlatform::GetiOSUIWindow();
    UIView* first = [[[UIView alloc] initWithFrame:window.bounds] autorelease];
    m_Delegate.launchScreenView = first;
    [window addSubview:first];
    [m_Delegate sceneDidDisconnect:m_Scene];
    EXPECT_EQ((void*)nil, (void*)first.superview);
    EXPECT_EQ((void*)nil, (void*)m_Delegate.launchScreenView);
    // UIKit finishes removing the old root controller on its next event-loop
    // pass. Reconnecting before that starts an overlapping appearance transition.
    EXPECT_TRUE(WaitUntil(^BOOL { return observer->m_DisappearanceCount == 1; }));
    [m_Delegate scene:m_Scene willConnectToSession:m_Scene.session options:g_ConnectionOptions];
    window = (UIWindow*)dmPlatform::GetiOSUIWindow();
    UIView* second = [[[UIView alloc] initWithFrame:window.bounds] autorelease];
    m_Delegate.launchScreenView = second;
    [window addSubview:second];
    [m_Delegate sceneDidBecomeActive:m_Scene];
    unsigned int before = g_UpdateCount;
    EXPECT_TRUE(WaitUntil(^BOOL { return g_UpdateCount > before + 2; }));
    EXPECT_EQ(2U, observer->m_AppearanceCount);
    EXPECT_EQ(1U, observer->m_DisappearanceCount);
    EXPECT_EQ((void*)nil, (void*)second.superview);
    EXPECT_EQ((void*)nil, (void*)m_Delegate.launchScreenView);
    [first removeFromSuperview];
    [second removeFromSuperview];
    m_Delegate.launchScreenView = nil;
    [observer willMoveToParentViewController:nil];
    [observer.view removeFromSuperview];
    [observer removeFromParentViewController];
}

// Fullscreen UIKit presentation detaches the game view. Engine callbacks must
// keep running so an extension can dismiss its native UI from an update.
TEST_F(iOSSceneApplication, UpdatesDuringFullscreenPresentation)
{
    ViewController* controller = m_Controller;
    UIViewController* modal = [[[UIViewController alloc] init] autorelease];
    modal.modalPresentationStyle = UIModalPresentationFullScreen;
    [controller presentViewController:modal animated:NO completion:nil];
    ASSERT_TRUE(WaitUntil(^BOOL { return controller.baseView.window == nil; }));
    ASSERT_EQ(UISceneActivationStateForegroundActive, m_Scene.activationState);
    ASSERT_NE((void*)nil, (void*)controller.baseView->displayLink);
    unsigned int before = g_UpdateCount;
    ASSERT_TRUE(WaitUntil(^BOOL { return g_UpdateCount > before + 2; }));
    g_DismissOnUpdate = YES;
    ASSERT_TRUE(WaitUntil(^BOOL { return controller.presentedViewController == nil && controller.baseView.window != nil; }));
}

// Replacing the render view, as reboot does, must also start updates when a
// fullscreen native controller still keeps the new view outside its window.
TEST_F(iOSSceneApplication, ReplaceViewDuringFullscreenPresentation)
{
    ViewController* controller = m_Controller;
    UIViewController* modal = [[[UIViewController alloc] init] autorelease];
    modal.modalPresentationStyle = UIModalPresentationFullScreen;
    [controller presentViewController:modal animated:NO completion:nil];
    ASSERT_TRUE(WaitUntil(^BOOL { return controller.baseView.window == nil; }));
    BaseView* previous = [controller.baseView retain];
    [controller createView:TRUE];
    EXPECT_NE((void*)previous, (void*)controller.baseView);
    EXPECT_EQ((void*)nil, (void*)previous->displayLink);
    [previous release];
    ASSERT_EQ((void*)nil, (void*)controller.baseView.window);
    ASSERT_NE((void*)nil, (void*)controller.baseView->displayLink);
    unsigned int before = g_UpdateCount;
    ASSERT_TRUE(WaitUntil(^BOOL { return g_UpdateCount > before + 2; }));
    g_DismissOnUpdate = YES;
    ASSERT_TRUE(WaitUntil(^BOOL { return controller.presentedViewController == nil && controller.baseView.window != nil; }));
}

// A real scene disconnection must invalidate the frame source and stop engine
// updates; reconnecting must resume updates using the retained view.
TEST_F(iOSSceneApplication, DisconnectStopsUpdates)
{
    BaseView* view = m_Controller.baseView;
    [m_Delegate sceneDidDisconnect:m_Scene];
    ASSERT_EQ((void*)nil, dmPlatform::GetiOSUIWindow());
    ASSERT_EQ((void*)nil, (void*)view->displayLink);
    unsigned int before = g_UpdateCount;
    [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    ASSERT_EQ(before, g_UpdateCount);
    [m_Delegate scene:m_Scene willConnectToSession:m_Scene.session options:g_ConnectionOptions];
    [m_Delegate sceneDidBecomeActive:m_Scene];
    ASSERT_EQ((void*)view, (void*)m_Controller.baseView);
    ASSERT_NE((void*)nil, (void*)view->displayLink);
    ASSERT_TRUE(WaitUntil(^BOOL { return g_UpdateCount > before + 2; }));
}

@interface CountingEAGLView : EAGLView
@property (nonatomic) unsigned int swapCount;
@end

@implementation CountingEAGLView
- (void)swapBuffers
{
    ++_swapCount;
    [super swapBuffers];
}
@end

static CountingEAGLView* CreateTestOpenGLView(UIView* parent)
{
    CountingEAGLView* view = [[CountingEAGLView alloc] initWithFrame:CGRectMake(0, 0, 32, 34)];
    EAGLContext* context = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES3];
    view.context = context;
    [context release];
    [parent addSubview:view];
    [view invalidateDisplayLink];
    [view layoutIfNeeded];
    return view;
}

static void ReleaseTestOpenGLView(CountingEAGLView* view, EAGLContext* previous)
{
    [view removeFromSuperview];
    [view release];
    [EAGLContext setCurrentContext:previous];
    [previous release];
}

static void CheckFrameOnInsetLayout(ViewController* controller, CountingEAGLView* view)
{
    unsigned int swaps = view.swapCount;
    glClearColor(1, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    controller.additionalSafeAreaInsets = UIEdgeInsetsMake(1, 0, 0, 0);
    controller.additionalSafeAreaInsets = UIEdgeInsetsZero;
    [view setNeedsLayout];
    [view layoutIfNeeded];
    EXPECT_EQ(swaps, view.swapCount);
    GLubyte pixel[4] = {};
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    EXPECT_EQ(255, (int)pixel[0]);
    EXPECT_EQ(0, (int)pixel[1]);
    EXPECT_EQ(255, (int)pixel[2]);
    EXPECT_EQ(255, (int)pixel[3]);
}

// Inset-only layout must preserve the frame even at fractional pixel sizes.
// Changes to bounds or scale must still resize the framebuffer.
TEST_F(iOSSceneApplication, OpenGLPreservesFrameOnInsetLayout)
{
    EAGLContext* previous = [[EAGLContext currentContext] retain];
    CountingEAGLView* view = CreateTestOpenGLView(m_Controller.view);
    int width = [view getWindowWidth];
    EXPECT_GT(width, 0);
    CheckFrameOnInsetLayout(m_Controller, view);

    view.frame = CGRectMake(0, 0, 64, 34);
    [view layoutIfNeeded];
    EXPECT_EQ(width * 2, [view getWindowWidth]);

    // At 2.25x the height is 76.5 pixels. EAGL decides how to round it.
    view.contentScaleFactor = 2.25;
    [view setNeedsLayout];
    [view layoutIfNeeded];
    EXPECT_EQ(144, [view getWindowWidth]);
    CheckFrameOnInsetLayout(m_Controller, view);

    // At 3x, shrinking from 64 to 63.875 points leaves the rounded width at 192.
    view.layer.contentsScale = 3.0;
    [view setNeedsLayout];
    [view layoutIfNeeded];
    EXPECT_EQ(192, [view getWindowWidth]);
    unsigned int swaps = view.swapCount;
    view.bounds = CGRectMake(0, 0, 63.875, 34);
    [view layoutIfNeeded];
    EXPECT_GT(view.swapCount, swaps);
    int resizedWidth = [view getWindowWidth];

    // Compare with a fresh allocation at the same bounds and scale.
    swaps = view.swapCount;
    [view removeFromSuperview];
    [m_Controller.view addSubview:view];
    [view invalidateDisplayLink];
    view.layer.contentsScale = 3.0;
    [view setNeedsLayout];
    [view layoutIfNeeded];
    EXPECT_GT(view.swapCount, swaps);
    EXPECT_EQ(resizedWidth, [view getWindowWidth]);

    ReleaseTestOpenGLView(view, previous);
}

static GLint LayoutAndGetColorEncoding(CountingEAGLView* view)
{
    [view setNeedsLayout];
    [view layoutIfNeeded];
    GLint encoding = 0;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING_EXT, &encoding);
    return encoding;
}

// A native extension can change the color format without resizing the view.
// Equivalent drawable properties must still preserve the rendered frame.
TEST_F(iOSSceneApplication, OpenGLUpdatesDrawableProperties)
{
    EAGLContext* previous = [[EAGLContext currentContext] retain];
    CountingEAGLView* view = CreateTestOpenGLView(m_Controller.view);
    CAEAGLLayer* layer = (CAEAGLLayer*)view.layer;
    EXPECT_EQ(GL_LINEAR, LayoutAndGetColorEncoding(view));

    NSMutableDictionary* properties = [NSMutableDictionary dictionaryWithDictionary:layer.drawableProperties];
    properties[kEAGLDrawablePropertyColorFormat] = kEAGLColorFormatSRGBA8;
    layer.drawableProperties = properties;
    EXPECT_EQ(GL_SRGB_EXT, LayoutAndGetColorEncoding(view));

    layer.drawableProperties = properties;
    CheckFrameOnInsetLayout(m_Controller, view);

    layer.drawableProperties = nil;
    EXPECT_EQ(GL_LINEAR, LayoutAndGetColorEncoding(view));
    CheckFrameOnInsetLayout(m_Controller, view);

    ReleaseTestOpenGLView(view, previous);
}

// Releasing an OpenGL view must run BaseView's cleanup and release both contexts;
// an empty EAGLView dealloc used to leak the view and all of these resources.
TEST_F(iOSSceneApplication, OpenGLViewDeallocation)
{
    EAGLContext* previousContext = [[EAGLContext currentContext] retain];
    NSAutoreleasePool* pool = [[NSAutoreleasePool alloc] init];
    EAGLView* view = [[EAGLView alloc] initWithFrame:CGRectMake(0, 0, 32, 32)];
    EAGLContext* context = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES3];
    EAGLContext* auxContext = [[EAGLContext alloc] initWithAPI:context.API sharegroup:context.sharegroup];
    EXPECT_NE((void*)nil, (void*)context);
    EXPECT_NE((void*)nil, (void*)auxContext);
    view.context = context;
    view.auxContext = auxContext;

    g_ReleasedObjects = 0;
    ReleaseObserver* observer = [[ReleaseObserver alloc] init];
    objc_setAssociatedObject(view, &g_ReleasedObjects, observer, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(context, &g_ReleasedObjects, observer, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(auxContext, &g_ReleasedObjects, observer, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [observer release];
    [context release];
    [auxContext release];
    [view setCurrentContext];
    [view release];
    [pool drain];
    EXPECT_EQ(1U, g_ReleasedObjects);
    EXPECT_EQ((void*)nil, (void*)[EAGLContext currentContext]);
    [EAGLContext setCurrentContext:previousContext];
    [previousContext release];
}

// UIKit must be able to read and set a copied marked-text style while composing
// text; the previously missing accessors could raise an unrecognized selector.
TEST_F(iOSSceneApplication, MarkedTextStyleDuringComposition)
{
    BaseView* view = m_Controller.baseView;
    ASSERT_TRUE([view respondsToSelector:@selector(markedTextStyle)]);
    ASSERT_TRUE([view respondsToSelector:@selector(setMarkedTextStyle:)]);
    EXPECT_EQ((void*)nil, (void*)view.markedTextStyle);
    EXPECT_TRUE([view becomeFirstResponder]);

    NSMutableDictionary* style = [[NSMutableDictionary alloc] initWithObjectsAndKeys:@1, NSUnderlineStyleAttributeName, nil];
    view.markedTextStyle = style;
    [style setObject:@2 forKey:NSUnderlineStyleAttributeName];
    [style release];
    EXPECT_EQ(1, [view.markedTextStyle[NSUnderlineStyleAttributeName] intValue]);
    view.markedTextStyle = view.markedTextStyle;
    EXPECT_EQ(1, [view.markedTextStyle[NSUnderlineStyleAttributeName] intValue]);

    [view setMarkedText:@"かな" selectedRange:NSMakeRange(2, 0)];
    EXPECT_TRUE([[view textInRange:view.markedTextRange] isEqualToString:@"かな"]);
    [view unmarkText];
    EXPECT_TRUE([[view textInRange:view.markedTextRange] isEqualToString:@""]);
    [view resignFirstResponder];
    view.markedTextStyle = nil;
    EXPECT_EQ((void*)nil, (void*)view.markedTextStyle);
}

// Both render views must release the copied style when replaced, cleared, or
// deallocated, so repeated composition and view recreation cannot leak its values.
TEST_F(iOSSceneApplication, MarkedTextStyleLifetime)
{
    ASSERT_TRUE([BaseView instancesRespondToSelector:@selector(setMarkedTextStyle:)]);
    EAGLContext* previousContext = [[EAGLContext currentContext] retain];
    Class viewClasses[] = {[MetalView class], [EAGLView class]};
    for (unsigned int i = 0; i < 2; ++i)
    {
        NSAutoreleasePool* pool = [[NSAutoreleasePool alloc] init];
        BaseView* view = [[viewClasses[i] alloc] initWithFrame:CGRectMake(0, 0, 32, 32)];
        g_ReleasedObjects = 0;
        SetObservedMarkedTextStyle(view);
        EXPECT_EQ(0U, g_ReleasedObjects);
        SetObservedMarkedTextStyle(view);
        EXPECT_EQ(1U, g_ReleasedObjects);
        view.markedTextStyle = nil;
        EXPECT_EQ(2U, g_ReleasedObjects);
        SetObservedMarkedTextStyle(view);
        [view release];
        [pool drain];
        EXPECT_EQ(3U, g_ReleasedObjects);
    }
    [EAGLContext setCurrentContext:previousContext];
    [previousContext release];
}

@interface SceneApplicationTestRunner : NSObject
- (void)runTests:(NSTimer*)timer;
@end

@implementation SceneApplicationTestRunner
- (void)runTests:(NSTimer*)timer
{
    g_TestsStarted = YES;
    exit(jc_test_run_all());
}
@end

static void* CreateTestEngine(int argc, char** argv)
{
    return &g_UpdateCount;
}

static int UpdateTestEngine(void* context)
{
    ++g_UpdateCount;
    if (g_UpdateCount == 1)
    {
        // Start only after the first update, outside the display-link callback,
        // so each test can keep processing UIKit and frames through its run loop.
        SceneApplicationTestRunner* runner = [[[SceneApplicationTestRunner alloc] init] autorelease];
        [NSTimer scheduledTimerWithTimeInterval:0.0 target:runner selector:@selector(runTests:) userInfo:nil repeats:NO];
    }
    if (g_DismissOnUpdate)
    {
        g_DismissOnUpdate = NO;
        [g_ApplicationDelegate.viewController dismissViewControllerAnimated:NO completion:nil];
    }
    return 0;
}

static void DestroyTestEngine(void* context)
{
}

static void GetTestEngineResult(void* context, int* action, int* exit_code, int* argc, char*** argv)
{
    *action = dmPlatform::APP_RUN_EXIT;
    *exit_code = 0;
    *argc = 0;
    *argv = 0;
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    NSAutoreleasePool* pool = [[NSAutoreleasePool alloc] init];
    SceneConnectionObserver* observer = [[[SceneConnectionObserver alloc] init] autorelease];
    dmPlatform::RegisteriOSSceneDelegate(observer);
    dmPlatform::RegisteriOSApplicationDelegate(observer);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        if (!g_TestsStarted)
        {
            fprintf(stderr, "Programmatic scene startup did not start engine updates\n");
            exit(1);
        }
    });
    dmPlatform::AppBootstrap(argc, argv, 0, 0, 0, CreateTestEngine, DestroyTestEngine, UpdateTestEngine, GetTestEngineResult);
    [pool drain];
    return 0;
}
