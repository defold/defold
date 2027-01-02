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
#include <emscripten.h>

#include <platform/window.hpp>
#include "../input.h"

// Chrome and Safari expose the horizontal component as wheelDelta when wheelDeltaY is zero.
static void SendMouseWheel(int x, int y)
{
    EM_ASM({
        DefoldPlatform.onMouseWheel({
            type: 'mousewheel', target: Module['canvas'],
            wheelDeltaX: $0, wheelDeltaY: $1, wheelDelta: $1 || $0
        });
    }, x, y);
}

// Rebooting must not replay scroll from the previous session, even when the scroll direction is flipped.
TEST(InputWeb, MouseScrollAfterReboot)
{
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    const double previous_wheel = EM_ASM_DOUBLE({ return DefoldPlatform.wheelPos; });
    const double previous_scroll = dmPlatform::GetMouseScroll(window);
    // At 2.25 steps the cancelling events below leave a nonzero rounding error.
    SendMouseWheel(0, 270);
    EXPECT_EQ(previous_scroll + 2.25, dmPlatform::GetMouseScroll(window));
    dmPlatform::CloseWindow(window);
    dmPlatform::DeleteWindow(window);

    // Cover both an idle first frame and a real event between binding creation and the first poll.
    struct Session
    {
        bool  m_Flip;
        float m_FirstDelta;
    };
    const Session sessions[] = {
        { false, 0.0f },
        { true,  0.0f },
        { false, 0.125f },
        { true,  0.125f },
    };
    dmInputDDF::MouseTrigger triggers[] = {
        { dmInputDDF::MOUSE_SCROLL, "scroll" },
        { dmInputDDF::MOUSE_WHEEL_UP, "up" },
        { dmInputDDF::MOUSE_WHEEL_DOWN, "down" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_MouseTrigger.m_Data = triggers;
    ddf.m_MouseTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sessions); ++i)
    {
        const Session& session = sessions[i];
        window = dmPlatform::NewWindow();
        ASSERT_NE((HWindow)0, window);
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmHID::NewContextParams hid_params;
        hid_params.m_FlipScrollDirection = session.m_Flip;
        dmHID::HContext hid = dmHID::NewContext(hid_params);
        dmHID::SetWindow(hid, window);
        ASSERT_TRUE(dmHID::Init(hid));
        dmInput::NewContextParams input_params = { hid, 0.5f, 0.2f, 0.2f };
        dmInput::HContext input = dmInput::NewContext(input_params);
        dmInput::HBinding binding = dmInput::NewBinding(input);
        dmInput::SetBinding(binding, &ddf);

        if (session.m_FirstDelta != 0.0f)
        {
            SendMouseWheel(0, (int)(session.m_FirstDelta * 120));
        }
        dmHID::Update(hid);
        dmInput::UpdateBinding(binding, 1.0f / 60.0f);
        const float expected = session.m_Flip ? -session.m_FirstDelta : session.m_FirstDelta;
        EXPECT_EQ(expected, dmInput::GetValue(binding, dmHashString64("scroll")));

        // The legacy triggers still compare the integer wheel against their initial zero packet.
        const dmhash_t wheel = dmHashString64(session.m_Flip ? "down" : "up");
        EXPECT_TRUE(dmInput::Pressed(binding, wheel));
        EXPECT_EQ(1.0f, dmInput::GetValue(binding, wheel));
        EXPECT_EQ(0.0f, dmInput::GetValue(binding, dmHashString64(session.m_Flip ? "up" : "down")));

        dmHID::Update(hid);
        dmInput::UpdateBinding(binding, 1.0f / 60.0f);
        EXPECT_EQ(0.0f, dmInput::GetValue(binding, dmHashString64("scroll")));
        EXPECT_TRUE(dmInput::Released(binding, wheel));

        // The browser converts these to 0.1, 0.2 and -0.3 steps before the next poll.
        SendMouseWheel(0, 12);
        SendMouseWheel(0, 24);
        SendMouseWheel(0, -36);
        dmHID::Update(hid);
        dmInput::UpdateBinding(binding, 1.0f / 60.0f);
        EXPECT_EQ(0.0f, dmInput::GetValue(binding, dmHashString64("scroll")));
        dmInput::ActionIterator iterator = dmInput::IterateActions(input);
        EXPECT_FALSE(dmInput::ActionIterateNext(&iterator));

        // A burst of 100 fractional steps and its exact opposite must also cancel in one frame.
        for (int j = 0; j < 100; ++j)
        {
            SendMouseWheel(0, 48);
        }
        SendMouseWheel(0, -4800);
        dmHID::Update(hid);
        dmInput::UpdateBinding(binding, 1.0f / 60.0f);
        EXPECT_EQ(0.0f, dmInput::GetValue(binding, dmHashString64("scroll")));
        iterator = dmInput::IterateActions(input);
        EXPECT_FALSE(dmInput::ActionIterateNext(&iterator));

        // A horizontal gesture must stay out of MOUSE_SCROLL, including when it crosses a legacy wheel step.
        SendMouseWheel(30, 0);
        dmHID::Update(hid);
        dmInput::UpdateBinding(binding, 1.0f / 60.0f);
        iterator = dmInput::IterateActions(input);
        EXPECT_FALSE(dmInput::ActionIterateNext(&iterator));

        SendMouseWheel(120, 0);
        dmHID::Update(hid);
        dmInput::UpdateBinding(binding, 1.0f / 60.0f);
        EXPECT_EQ(0.0f, dmInput::GetValue(binding, dmHashString64("scroll")));
        EXPECT_TRUE(dmInput::Pressed(binding, wheel));
        EXPECT_EQ(1.0f, dmInput::GetValue(binding, wheel));

        // A diagonal gesture must report only its signed vertical component.
        SendMouseWheel(60, -30);
        dmHID::Update(hid);
        dmInput::UpdateBinding(binding, 1.0f / 60.0f);
        EXPECT_EQ(session.m_Flip ? 0.25f : -0.25f, dmInput::GetValue(binding, dmHashString64("scroll")));
        EXPECT_TRUE(dmInput::Released(binding, wheel));

        dmInput::DeleteBinding(binding);
        dmInput::DeleteContext(input);
        dmHID::Final(hid);
        dmHID::DeleteContext(hid);
        dmPlatform::CloseWindow(window);
        dmPlatform::DeleteWindow(window);
    }
    EM_ASM({
        DefoldPlatform.wheelPos = $0;
        DefoldPlatform.scrollY = $1;
    }, previous_wheel, previous_scroll);
}

int main(int argc, char** argv)
{
    // Supply the browser APIs used by the native web window when running under Node.
    EM_ASM({
        if (typeof document !== 'undefined') {
            return;
        }
        if (typeof navigator === 'undefined') {
            globalThis.navigator = {};
        }
        Module['canvas'] = ({
            width: 640, height: 480,
            addEventListener: function() {},
            removeEventListener: function() {},
            getBoundingClientRect: function() { return { left: 0, top: 0, right: 640, bottom: 480 }; }
        });
        globalThis.document = ({
            activeElement: Module['canvas'],
            addEventListener: function() {},
            removeEventListener: function() {}
        });
        globalThis.MutationObserver = function() {
            this.observe = function() {};
            this.disconnect = function() {};
            this.takeRecords = function() { return []; };
        };
    });
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
