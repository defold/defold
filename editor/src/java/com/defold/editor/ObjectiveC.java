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

package com.defold.editor;

import com.sun.jna.Function;
import com.sun.jna.Library;
import com.sun.jna.NativeLibrary;
import com.sun.jna.Pointer;

import java.nio.charset.StandardCharsets;
import java.util.Map;

final class ObjectiveC {
    static final NativeLibrary RUNTIME = NativeLibrary.getInstance("objc",
            Map.of(Library.OPTION_STRING_ENCODING, StandardCharsets.UTF_8.name()));
    private static final Function MSG_SEND = RUNTIME.getFunction("objc_msgSend");

    private ObjectiveC() {}

    static Pointer objcClass(String name) {
        return RUNTIME.getFunction("objc_getClass").invokePointer(new Object[]{name});
    }

    static Pointer selector(String name) {
        return RUNTIME.getFunction("sel_registerName").invokePointer(new Object[]{name});
    }

    static Pointer string(String value) {
        return send(objcClass("NSString"), "stringWithUTF8String:", value);
    }

    private static Object[] messageArguments(Pointer receiver, String selector, Object... arguments) {
        Object[] result = new Object[arguments.length + 2];
        result[0] = receiver;
        result[1] = selector(selector);
        System.arraycopy(arguments, 0, result, 2, arguments.length);
        return result;
    }

    static Pointer send(Pointer receiver, String selector, Object... arguments) {
        return MSG_SEND.invokePointer(messageArguments(receiver, selector, arguments));
    }

    static void sendVoid(Pointer receiver, String selector, Object... arguments) {
        MSG_SEND.invokeVoid(messageArguments(receiver, selector, arguments));
    }
}
