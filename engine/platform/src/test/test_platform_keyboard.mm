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
#include <testmain/testmain.h>
#include <stdlib.h>

#include "../platform_window_ios.h"
#include "../platform_window_constants.h"
#include "../platform_app.h"
#import <UIKit/UIKit.h>

static void OnCharacter(void* user_data, int character)
{
    NSMutableArray* characters = (NSMutableArray*)user_data;
    [characters addObject:@(character)];
}

// Deliver supplementary characters once each, skip lone surrogates and keep Enter as a key press.
TEST(dmPlatform, InsertSupplementaryCharacters)
{
    HWindow window = WindowNew();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_METAL;
    ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));

    NSMutableArray* characters = [NSMutableArray array];
    WindowSetKeyboardCharCallback(window, OnCharacter, characters);
    id<UIKeyInput> view = (id<UIKeyInput>)dmPlatform::GetiOSUIView();
    [view insertText:@"A\U0001f603\U0001f603\u00e9"];
    const unichar mixed[] = { 0xd800, 'B', 0xdfff, 0xd800, 0xdc00, 0xdbff, 0xdfff, 0xd800 };
    [view insertText:[NSString stringWithCharacters:mixed length:sizeof(mixed) / sizeof(mixed[0])]];
    EXPECT_FALSE(WindowGetKey(window, dmPlatform::PLATFORM_KEY_ENTER));
    [view insertText:@"\n"];
    EXPECT_TRUE(WindowGetKey(window, dmPlatform::PLATFORM_KEY_ENTER));
    WindowDelete(window);

    NSArray* expected = @[@0x41, @0x1f603, @0x1f603, @0xe9, @0x42, @0x10000, @0x10ffff];
    EXPECT_TRUE([characters isEqualToArray:expected]);
}

static void* RunTests(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    exit(jc_test_run_all());
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    dmPlatform::AppBootstrap(argc, argv, 0, 0, 0, RunTests, 0, 0, 0);
    return 0;
}
