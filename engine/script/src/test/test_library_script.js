const assert = require("assert");
const fs = require("fs");
const path = require("path");
const vm = require("vm");

const libraryPath = path.join(__dirname, "../../lib/js/library_script.js");
// Call JavaScript callbacks directly in place of Emscripten's WASM function pointers.
const source = fs.readFileSync(libraryPath, "utf8").replace(
    /\{\{\{\s*makeDynCall\('[^']+', '([^']+)'\)\s*\}\}\}/g, "$1");

// XHR must receive the requested bytes in an unshared buffer, copying only for threaded builds (#14187).
function testHttpRequestBody(shared) {
    const memory = new WebAssembly.Memory({ initial: 1, maximum: 1, shared });
    const heap = new Uint8Array(memory.buffer);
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

    const request = context.LibraryScript.dmScriptHttpRequestAsync;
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

testHttpRequestBody(true);
testHttpRequestBody(false);
