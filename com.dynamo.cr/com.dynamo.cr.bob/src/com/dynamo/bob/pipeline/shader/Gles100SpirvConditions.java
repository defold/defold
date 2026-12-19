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

package com.dynamo.bob.pipeline.shader;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.IntBuffer;
import java.util.HashMap;
import java.util.Map;

// Only the GLES100 retry uses this copy. The SSA and constant propagation
// passes preserve block and instruction IDs but can create new constants.
final class Gles100SpirvConditions {
    private static final int OP_TYPE_BOOL = 20;
    private static final int OP_CONSTANT_TRUE = 41;
    private static final int OP_CONSTANT_FALSE = 42;
    private static final int OP_CONSTANT_COMPOSITE = 44;
    private static final int OP_FUNCTION = 54;
    private static final int OP_SELECT = 169;
    private static final int OP_LABEL = 248;
    private static final int OP_BRANCH_CONDITIONAL = 250;

    private static final int ID_BOUND = 3;
    private static final int HEADER_WORDS = 5;
    private static final int BOOL_CONSTANT_WORDS = 3;

    // Branches have no result ID. Match their block and both successors.
    private record Branch(int block, int onTrue, int onFalse) {}

    private final byte[] spirv;
    private final IntBuffer words;
    private final Map<Branch, Integer> branches = new HashMap<>();
    private final Map<Integer, Integer> selectConditions = new HashMap<>();
    private final Map<Integer, Boolean> constants = new HashMap<>();
    private final Map<Boolean, Integer> scalarIds = new HashMap<>();
    private final IntBuffer newConstants = IntBuffer.allocate(2 * BOOL_CONSTANT_WORDS);
    private int boolType;
    private int firstFunction;

    Gles100SpirvConditions(byte[] spirv) throws IOException {
        this.spirv = spirv;
        words = ByteBuffer.wrap(spirv).order(ByteOrder.LITTLE_ENDIAN).asIntBuffer();
        int block = 0;
        for (int i = HEADER_WORDS; i < words.limit();) {
            int count = words.get(i) >>> 16;
            int opcode = words.get(i) & 0xffff;
            if (count == 0 || count > words.limit() - i) {
                throw new IOException("Invalid SPIR-V instruction length at word " + i);
            }
            switch (opcode) {
                case OP_TYPE_BOOL -> boolType = words.get(i + 1);
                case OP_CONSTANT_TRUE, OP_CONSTANT_FALSE -> {
                    int id = words.get(i + 2);
                    boolean value = opcode == OP_CONSTANT_TRUE;
                    constants.put(id, value);
                    scalarIds.put(value, id);
                }
                case OP_CONSTANT_COMPOSITE -> readBooleanMask(i, count);
                case OP_FUNCTION -> {
                    if (firstFunction == 0) firstFunction = i;
                }
                case OP_LABEL -> block = words.get(i + 1);
                case OP_BRANCH_CONDITIONAL -> branches.put(
                        new Branch(block, words.get(i + 2), words.get(i + 3)), i + 1);
                // OpSelect has a result ID followed by its condition and two source IDs.
                case OP_SELECT -> selectConditions.put(words.get(i + 2), i + 3);
            }
            i += count;
        }
    }

    // A vector mix can discard one input only when every component selects the same side.
    private void readBooleanMask(int start, int count) {
        if (count <= 3) return;
        Boolean value = constants.get(words.get(start + 3));
        if (value == null) return;
        for (int i = start + 4; i < start + count; ++i) {
            if (!value.equals(constants.get(words.get(i)))) return;
        }
        constants.put(words.get(start + 2), value);
    }

    boolean hasConditions() {
        return !branches.isEmpty() || !selectConditions.isEmpty();
    }

    // Resolve by value in the original module. A new constant in the analysis
    // may use an ID that does not exist in this module.
    private int booleanId(boolean value) {
        return scalarIds.computeIfAbsent(value, key -> {
            int id = words.get(ID_BOUND);
            words.put(ID_BOUND, id + 1);
            int opcode = key ? OP_CONSTANT_TRUE : OP_CONSTANT_FALSE;
            newConstants.put((BOOL_CONSTANT_WORDS << 16) | opcode).put(boolType).put(id);
            return id;
        });
    }

    private Boolean conditionAt(Integer offset) {
        return offset == null ? null : constants.get(words.get(offset));
    }

    boolean fold(Gles100SpirvConditions analysis) {
        boolean changed = false;
        for (var entry : branches.entrySet()) {
            Boolean value = analysis.conditionAt(analysis.branches.get(entry.getKey()));
            int offset = entry.getValue();
            if (value != null && !value.equals(conditionAt(offset))) {
                words.put(offset, booleanId(value));
                changed = true;
            }
        }
        for (var entry : selectConditions.entrySet()) {
            Boolean value = analysis.conditionAt(analysis.selectConditions.get(entry.getKey()));
            int offset = entry.getValue();
            int onTrue = offset + 1;
            int onFalse = offset + 2;
            if (value != null && words.get(onTrue) != words.get(onFalse)) {
                // Use both operands from the original module. spirv-opt simplifies
                // identical inputs and removes the discarded input's dead code.
                words.put(value ? onFalse : onTrue, words.get(value ? onTrue : onFalse));
                changed = true;
            }
        }
        return changed;
    }

    byte[] toByteArray() {
        if (newConstants.position() == 0) return spirv;
        // SPIR-V declares constants before functions. Existing IDs and block targets stay intact.
        ByteBuffer result = ByteBuffer.allocate(spirv.length + newConstants.position() * Integer.BYTES)
                .order(ByteOrder.LITTLE_ENDIAN);
        result.asIntBuffer()
                .put(words.slice(0, firstFunction))
                .put(newConstants.duplicate().flip())
                .put(words.slice(firstFunction, words.limit() - firstFunction));
        return result.array();
    }
}
