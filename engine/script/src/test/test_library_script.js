const assert = require("assert");
const fs = require("fs");
const path = require("path");
const vm = require("vm");

const libraryPath = path.join(__dirname, "../../lib/js/library_script.js");
// Call JavaScript callbacks directly in place of Emscripten's WASM function pointers.
const source = fs.readFileSync(libraryPath, "utf8").replace(
    /\{\{\{\s*makeDynCall\('[^']+', '([^']+)'\)\s*\}\}\}/g, "$1");

function createEnvironment(heap, shared) {
    const requests = [];
    const context = {
        ArrayBuffer,
        SharedArrayBuffer: shared ? SharedArrayBuffer : undefined,
        HEAPU8: heap,
        autoAddDeps() {},
        addToLibrary() {},
        UTF8ToString: value => value,
        XMLHttpRequest: class {
            open() {}
            send(...args) { requests.push(args); }
        }
    };
    vm.runInNewContext(source, context, { filename: libraryPath });

    return { request: context.LibraryScript.dmScriptHttpRequestAsync, requests };
}

// XHR must receive the requested bytes in an unshared buffer, copying only for threaded builds (#14187).
function testHttpRequestBody(shared) {
    const memory = new WebAssembly.Memory({ initial: 1, maximum: 1, shared });
    const heap = new Uint8Array(memory.buffer);
    const { request, requests } = createEnvironment(heap, shared);
    heap.set([1, 0, 255, 128, 2], 16);
    request("POST", "/", "", 0, 0, 0, 0, 17, 3, 0);
    request("POST", "/", "", 0, 0, 0, 0, 0, 0, 0);

    assert.strictEqual(requests.length, 2);
    const body = requests[0][0];
    assert.ok(body.buffer instanceof ArrayBuffer);
    assert.deepStrictEqual(Array.from(body), [0, 255, 128]);
    if (!shared) assert.strictEqual(body.buffer, memory.buffer);
    assert.deepStrictEqual(requests[1], []);
}

// Signed Wasm pointers above 2 GiB must select the correct body range, including an end at 4 GiB (#14187).
function testHttpRequestBodyWithSignedPointer() {
    const data = Uint8Array.of(0, 255, 128, 2, 0);
    for (const offset of [0x80000010, 0xfffffffb]) {
        // Record the range on a small shared heap so CI does not need a multi-gigabyte allocation.
        const ranges = [];
        const heap = {
            buffer: new SharedArrayBuffer(data.length),
            slice(start, end) {
                ranges.push([start, end]);
                return data.slice();
            }
        };
        const { request, requests } = createEnvironment(heap, true);
        request("POST", "/", "", 0, 0, 0, 0, offset | 0, data.length, 0);

        assert.deepStrictEqual(ranges, [[offset, offset + data.length]]);
        assert.strictEqual(requests.length, 1);
        assert.ok(requests[0][0].buffer instanceof ArrayBuffer);
        assert.deepStrictEqual(Array.from(requests[0][0]), Array.from(data));
    }
}

testHttpRequestBody(true);
testHttpRequestBody(false);
testHttpRequestBodyWithSignedPointer();
