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

import com.sun.jna.Callback;
import com.sun.jna.Pointer;
import javafx.application.Platform;

import static com.defold.editor.ObjectiveC.objcClass;
import static com.defold.editor.ObjectiveC.selector;
import static com.defold.editor.ObjectiveC.send;
import static com.defold.editor.ObjectiveC.sendVoid;
import static com.defold.editor.ObjectiveC.string;

public final class MacOSDockMenu {
    // Cocoa keeps the native menu and callback addresses for the application's
    // lifetime. Keep the Java callbacks reachable for just as long.
    private static final MacOSDockMenu INSTANCE = new MacOSDockMenu();

    public interface MenuCallback extends Callback {
        Pointer invoke(Pointer receiver, Pointer selector, Pointer application);
    }

    public interface ActionCallback extends Callback {
        void invoke(Pointer receiver, Pointer selector, Pointer sender);
    }

    private Pointer menu;
    private Pointer menuItem;
    private Runnable openNewWindow;
    private final MenuCallback menuCallback = (receiver, selector, application) -> menu;
    private final ActionCallback actionCallback = (receiver, selector, sender) -> openNewWindow.run();

    private MacOSDockMenu() {}

    public static MacOSDockMenu install(Runnable openNewWindow) {
        checkEventThread();
        INSTANCE.openNewWindow = openNewWindow;
        if (INSTANCE.menu == null) {
            INSTANCE.createMenu();
        }
        return INSTANCE;
    }

    public void setLabel(String label) {
        checkEventThread();
        sendVoid(menuItem, "setTitle:", string(label));
    }

    private static void checkEventThread() {
        if (!Platform.isFxApplicationThread()) {
            throw new IllegalStateException("The macOS Dock menu must be accessed on the JavaFX thread");
        }
    }

    private void createMenu() {
        Pointer application = send(objcClass("NSApplication"), "sharedApplication");
        Pointer delegate = send(application, "delegate");
        if (delegate == null) {
            throw new IllegalStateException("The macOS application delegate is not available");
        }
        Pointer delegateClass = ObjectiveC.RUNTIME.getFunction("object_getClass").invokePointer(new Object[]{delegate});

        // AWT's Taskbar.setMenu() does not install a Dock menu when JavaFX owns
        // NSApplication. Add only the missing Dock callback to its existing
        // delegate, preserving JavaFX's window, activation, and quit handling.
        addMethod(delegateClass, "defoldOpenNewWindow:", actionCallback, "v@:@");
        addMethod(delegateClass, "applicationDockMenu:", menuCallback, "@@:@");

        Pointer newMenu = send(send(objcClass("NSMenu"), "alloc"), "initWithTitle:", string(""));
        Pointer newItem = send(send(objcClass("NSMenuItem"), "alloc"), "initWithTitle:action:keyEquivalent:",
                string(""), selector("defoldOpenNewWindow:"), string(""));
        sendVoid(newItem, "setTarget:", delegate);
        sendVoid(newMenu, "addItem:", newItem);
        menu = newMenu;
        menuItem = newItem;
        sendVoid(newItem, "release"); // The menu retains its item.
        // Refresh Cocoa's delegate capabilities after adding the Dock callback.
        sendVoid(application, "setDelegate:", delegate);
    }

    private void addMethod(Pointer objcClass, String name, Callback callback, String types) {
        Pointer selector = selector(name);
        if (ObjectiveC.RUNTIME.getFunction("class_getInstanceMethod").invokePointer(new Object[]{objcClass, selector}) != null) {
            throw new IllegalStateException("The macOS application already implements: " + name);
        }
        byte added = (Byte) ObjectiveC.RUNTIME.getFunction("class_addMethod").invoke(Byte.TYPE,
                new Object[]{objcClass, selector, callback, types});
        if (added == 0) {
            throw new IllegalStateException("Cannot add macOS Dock menu method: " + name);
        }
    }
}
