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
#include "texc.h"

static uint8_t g_Preview[4];

static bool CreatePreviewBeforeMain()
{
    const uint8_t input[4] = { 255, 15, 25, 35 };
    dmTexc::CreatePreviewImage(1, 1, sizeof(input), input, g_Preview);
    return true;
}

static const bool g_PreviewCreated = CreatePreviewBeforeMain();

// A public texc call from another translation unit's global initializer must work before main.
TEST(TexcStaticInit, PreviewBeforeMain)
{
    ASSERT_TRUE(g_PreviewCreated);
    ASSERT_EQ(35, g_Preview[0]);
    ASSERT_EQ(25, g_Preview[1]);
    ASSERT_EQ(15, g_Preview[2]);
    ASSERT_EQ(255, g_Preview[3]);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
