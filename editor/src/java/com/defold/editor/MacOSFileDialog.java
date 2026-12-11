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

import com.sun.jna.Pointer;
import javafx.application.Platform;

import java.util.concurrent.Callable;

import static com.defold.editor.ObjectiveC.objcClass;
import static com.defold.editor.ObjectiveC.selector;
import static com.defold.editor.ObjectiveC.send;
import static com.defold.editor.ObjectiveC.sendVoid;
import static com.defold.editor.ObjectiveC.string;

public final class MacOSFileDialog {
    private MacOSFileDialog() {}

    public static <T> T withEditMenu(String edit, String cut, String copy, String paste, String selectAll,
                                     Callable<T> showDialog) throws Exception {
        if (!Platform.isFxApplicationThread()) {
            throw new IllegalStateException("The macOS file dialog must be shown on the JavaFX thread");
        }

        Pointer mainMenu = send(send(objcClass("NSApplication"), "sharedApplication"), "mainMenu");
        Pointer title = string(edit);
        Pointer menu = send(send(objcClass("NSMenu"), "alloc"), "initWithTitle:", title);
        Pointer item = send(send(objcClass("NSMenuItem"), "alloc"), "initWithTitle:action:keyEquivalent:",
                title, null, string(""));
        try {
            // Leave the actions untargeted so AppKit sends them to the file panel's focused text field.
            addEditCommand(menu, cut, "cut:", "x");
            addEditCommand(menu, copy, "copy:", "c");
            addEditCommand(menu, paste, "paste:", "v");
            addEditCommand(menu, selectAll, "selectAll:", "a");
            sendVoid(item, "setSubmenu:", menu);
            sendVoid(mainMenu, "addItem:", item);
            return showDialog.call();
        } finally {
            sendVoid(send(item, "menu"), "removeItem:", item);
            sendVoid(item, "release");
            sendVoid(menu, "release");
        }
    }

    private static void addEditCommand(Pointer menu, String title, String action, String key) {
        send(menu, "addItemWithTitle:action:keyEquivalent:", string(title), selector(action), string(key));
    }
}
