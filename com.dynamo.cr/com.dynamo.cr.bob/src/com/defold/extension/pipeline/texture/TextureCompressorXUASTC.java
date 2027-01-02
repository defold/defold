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

package com.defold.extension.pipeline.texture;

import com.dynamo.bob.pipeline.Texc;
import com.dynamo.bob.pipeline.TexcLibraryJni;
import com.dynamo.graphics.proto.Graphics.TextureImage;

public class TextureCompressorXUASTC implements ITextureCompressor {
    public static final String TextureCompressorName = "XUASTC";
    public static final String DefaultPresetName = "XUASTC_EFFORT_3";
    private static final String EffortOption = "xuastc_effort";
    private static final String QualityOption = "xuastc_quality";
    private static final int DefaultQuality = 75;
    private static final int MaxEffort = 10;

    public TextureCompressorXUASTC() {
        for (int effort = 0; effort <= MaxEffort; ++effort) {
            String name = "XUASTC_EFFORT_" + effort;
            String label = "Effort " + effort + (DefaultPresetName.equals(name) ? " (default)" : "");
            TextureCompressorPreset preset = new TextureCompressorPreset(name, label, TextureCompressorName);
            preset.setOptionInt(EffortOption, effort);
            preset.setOptionInt(QualityOption, DefaultQuality);
            TextureCompression.registerPreset(preset);
        }
    }

    public static String resolvePresetName(String name) {
        if (name == null || name.isEmpty() || TextureCompressorName.equals(name)) {
            return DefaultPresetName;
        }
        // Earlier profiles could retain the previous compressor's preset when switching to XUASTC.
        TextureCompressorPreset preset = TextureCompression.getPreset(name);
        return preset != null && !TextureCompressorName.equals(preset.getCompressorName()) ? DefaultPresetName : name;
    }

    public static Integer getEffort(TextureCompressorPreset preset) {
        return preset.getOptionInt(EffortOption);
    }

    private static Integer getQuality(TextureCompressorPreset preset) {
        if (!preset.getOptions().containsKey(QualityOption)) {
            return DefaultQuality;
        }
        return preset.getOptionInt(QualityOption);
    }

    public String getName() {
        return TextureCompressorName;
    }

    public boolean supportsTextureFormat(TextureImage.TextureFormat format) {
        return TextureCompressorASTC.isASTCFormat(format);
    }

    public boolean supportsTextureCompressorPreset(TextureCompressorPreset preset) {
        Integer effort = getEffort(preset);
        Integer quality = getQuality(preset);
        return TextureCompressorName.equals(preset.getCompressorName())
                && effort != null && effort >= 0 && effort <= MaxEffort
                && quality != null && quality >= 0 && quality <= 100;
    }

    public byte[] compress(TextureCompressorPreset preset, TextureCompressorParams params, byte[] input) {
        Texc.BasisUEncodeSettings settings = TextureCompressorBasisU.createSettings(params, input);
        settings.xuastc = true;
        settings.xuastc_quality = getQuality(preset);
        settings.xuastc_effort = getEffort(preset);
        return TexcLibraryJni.BasisUEncode(settings);
    }
}
