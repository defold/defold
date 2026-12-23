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

package com.defold.control;

import javafx.event.EventHandler;
import javafx.scene.AccessibleAttribute;
import javafx.scene.control.FocusModel;
import javafx.scene.control.Skin;
import javafx.scene.control.TreeItem;
import javafx.scene.control.TreeView;

public class ExtendedTreeView<T> extends TreeView<T> {

    public ExtendedTreeView() {
        // JavaFX queues a focus shift based on the old row. A second tree
        // change or an explicit selection in the same pulse makes it stale.
        // Track the focused item synchronously across structural changes.
        var model = new FocusModel<TreeItem<T>>() {
            @Override
            protected int getItemCount() {
                return getExpandedItemCount();
            }

            @Override
            protected TreeItem<T> getModelItem(int index) {
                return getTreeItem(index);
            }
        };
        setFocusModel(model);
        model.focusedIndexProperty().addListener(observable ->
                notifyAccessibleAttributeChanged(AccessibleAttribute.FOCUS_ITEM));
        showRootProperty().addListener(observable -> {
            if (model.getFocusedItem() != null) {
                model.focus(Math.max(0, getRow(model.getFocusedItem())));
            }
        });
        EventHandler<TreeItem.TreeModificationEvent<T>> updateFocus = event -> {
            var item = model.getFocusedItem();
            if (item == null) {
                return;
            }
            int row = getRow(item);
            if (row < 0) {
                // A collapse hides the item. On removal, follow the selection
                // model's choice of successor.
                model.focus(event.wasCollapsed() ? getRow(event.getTreeItem()) : getSelectionModel().getSelectedIndex());
            } else if (row != model.getFocusedIndex()) {
                model.focus(row);
            }
        };
        rootProperty().addListener((observable, oldRoot, newRoot) -> {
            if (oldRoot != null) {
                oldRoot.removeEventHandler(TreeItem.expandedItemCountChangeEvent(), updateFocus);
            }
            if (newRoot != null) {
                newRoot.addEventHandler(TreeItem.expandedItemCountChangeEvent(), updateFocus);
            }
        });
    }

    @Override
    protected Skin<?> createDefaultSkin() {
        return new ExtendedTreeViewSkin<>(this);
    }
}
