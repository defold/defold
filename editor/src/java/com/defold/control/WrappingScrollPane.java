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

import javafx.geometry.Orientation;
import javafx.scene.Node;
import javafx.scene.control.ScrollPane;

/**
 * A ScrollPane for content that wraps to its width, such as a TextFlow, shown
 * with fitToWidth and scrolled vertically.
 *
 * ScrollPane reports no content bias, so its parent asks for its preferred
 * height without a width, and wrapping content answers with its unwrapped
 * height. This pane reports a horizontal content bias and measures the content
 * at the given width. The height is rounded up the same way ScrollPaneSkin
 * rounds the content size when it decides whether to show the vertical
 * scrollbar, so content that fits never gets a scrollbar.
 */
public final class WrappingScrollPane extends ScrollPane {
    @Override
    public Orientation getContentBias() {
        return Orientation.HORIZONTAL;
    }

    @Override
    protected double computePrefHeight(double width) {
        Node content = getContent();
        if (content == null) {
            return snappedTopInset() + snappedBottomInset();
        }
        double contentWidth = width < 0.0
                ? -1.0
                : snapSizeX(width - snappedLeftInset() - snappedRightInset());
        return snappedTopInset() + snapSizeY(content.prefHeight(contentWidth)) + snappedBottomInset();
    }
}
