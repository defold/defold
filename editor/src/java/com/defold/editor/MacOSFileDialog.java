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
import javafx.stage.FileChooser;
import javafx.stage.Window;

import java.io.File;

import static com.defold.editor.ObjectiveC.objcClass;
import static com.defold.editor.ObjectiveC.selector;
import static com.defold.editor.ObjectiveC.send;
import static com.defold.editor.ObjectiveC.sendVoid;
import static com.defold.editor.ObjectiveC.string;

public final class MacOSFileDialog {
    private MacOSFileDialog() {}

    public static File showOpenDialog(FileChooser chooser, Window owner, String edit, String cut, String copy,
                                      String paste, String selectAll) {
        if (!Platform.isFxApplicationThread()) {
            throw new IllegalStateException("The macOS file dialog must be shown on the JavaFX thread");
        }

        Pointer mainMenu = send(send(objcClass("NSApplication"), "sharedApplication"), "mainMenu");
        Pointer title = string(edit);
        Pointer menu = send(send(objcClass("NSMenu"), "alloc"), "initWithTitle:", title);
        Pointer item = null;
        try {
            // Leave the actions untargeted so AppKit sends them to the file panel's focused text field.
            addEditCommand(menu, cut, "cut:", "x");
            addEditCommand(menu, copy, "copy:", "c");
            addEditCommand(menu, paste, "paste:", "v");
            addEditCommand(menu, selectAll, "selectAll:", "a");
            item = send(objcClass("NSMenuItem"), "new");
            sendVoid(item, "setTitle:", title);
            sendVoid(item, "setSubmenu:", menu);
            sendVoid(mainMenu, "addItem:", item);
            return chooser.showOpenDialog(owner);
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
