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

package com.dynamo.bob.pipeline;

import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.render.proto.Render.RenderPrototypeDesc;
import com.google.protobuf.Message;
import org.junit.Before;
import org.junit.Test;

import java.util.List;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

public class RenderPrototypeBuilderTest extends AbstractProtoBuilderTest {

    @Before
    public void setup() {
        addTestFiles();
    }

    @Test
    public void testDataMigration() throws Exception {
        addFile("/test.render_script", "");

        StringBuilder srcShader = new StringBuilder();
        srcShader.append("void main() {}\n");

        addFile("/testDataMigration.vp", srcShader.toString());
        addFile("/testDataMigration.fp", srcShader.toString());

        String materialSrc = "name: \"test_material\"\n"
                + "vertex_program: \"/testDataMigration.vp\"\n"
                + "fragment_program: \"/testDataMigration.fp\"\n";
        addFile("/test.material", materialSrc);

        {
            final String srcOneMaterial =
                    "script: \"/test.render_script\"\n"
                    + "materials {\n"
                    + "   name: \"test\"\n"
                    + "   material: \"/test.material\"\n"
                    + "}\n";

            List<Message> outputs = build("/test.render", srcOneMaterial);
            RenderPrototypeDesc output = getMessage(outputs, RenderPrototypeDesc.class);

            assertEquals(0, output.getMaterialsList().size());
            assertEquals(1, output.getRenderResourcesList().size());

            RenderPrototypeDesc.RenderResourceDesc res_desc = output.getRenderResourcesList().get(0);
            assertEquals("test", res_desc.getName());
            assertEquals(res_desc.getPath(), ResourceUtil.minifyPath("/test.materialc"));
        }

        {
            final String srcOneMaterialOneRenderResource =
                    "script: \"/test.render_script\"\n"
                    + "materials {\n"
                    + "   name: \"test\"\n"
                    + "   material: \"/test.material\"\n"
                    + "}\n"
                    + "render_resources {\n"
                    + "   name: \"test_2\"\n"
                    + "   path: \"/test.material\"\n"
                    + "}\n";

            RenderPrototypeDesc output = getMessage(build("/test2.render", srcOneMaterialOneRenderResource), RenderPrototypeDesc.class);

            assertEquals(0, output.getMaterialsList().size());
            assertEquals(2, output.getRenderResourcesList().size());

            RenderPrototypeDesc.RenderResourceDesc res_desc_1 = output.getRenderResourcesList().get(0);
            assertEquals("test", res_desc_1.getName());
            assertEquals(res_desc_1.getPath(), ResourceUtil.minifyPath("/test.materialc"));

            RenderPrototypeDesc.RenderResourceDesc res_desc_2 = output.getRenderResourcesList().get(1);
            assertEquals("test_2", res_desc_2.getName());
            assertEquals(res_desc_2.getPath(), ResourceUtil.minifyPath("/test.materialc"));
        }

        {
            final String srcDuplicateResourceNames =
                    "script: \"/test.render_script\"\n"
                    + "materials {\n"
                    + "   name: \"test\"\n"
                    + "   material: \"/test.material\"\n"
                    + "}\n"
                    + "render_resources {\n"
                    + "   name: \"test\"\n"
                    + "   path: \"/test.material\"\n"
                    + "}\n";

            boolean didFail = false;
            try {
                List<Message> outputs = build("/test3.render", srcDuplicateResourceNames);
            } catch (CompileExceptionError e) {
                didFail = true;
                assertTrue(e.getMessage().contains("contain one or more entries with duplicate names"));
            }
            assertTrue(didFail);
        }
    }
}
