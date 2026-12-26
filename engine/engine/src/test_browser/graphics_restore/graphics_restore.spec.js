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

// Real graphics context losses in the browser: WEBGL_lose_context on WebGL, GPUDevice.destroy()
// on WebGPU. The project (project/) shows the restored resource kinds in a grid of screen cells; the
// game reports events and states through window.testbed and takes commands from the page.

const { test: base, expect } = require("@playwright/test");
const { readFile } = require("node:fs/promises");
const { createServer } = require("node:http");
const path = require("node:path");
const { decodePng, differingFraction } = require("./png");

const MIME = { ".html": "text/html", ".js": "text/javascript", ".wasm": "application/wasm", ".json": "application/json" };
// A restore in the same engine draws the same pixels; a new engine may round dynamic glyphs differently
const CELL_TOLERANCE = 0;
const REBOOT_CELL_TOLERANCE = 2;
const CELL_BAD_FRACTION = 0;
// Particles start from random seeds, so they differ between engine instances
const RANDOM_CELLS = new Set(["particlefx", "gui_particlefx"]);
// Runtime textures that the game deliberately doesn't upload again after a loss
const NOT_REUPLOADED = new Set(["runtime_texture_control", "runtime_texture_filter", "gui_new_texture.control"]);
const WEBGL_OBJECT_TABLES = ["buffers", "framebuffers", "programs", "renderbuffers", "shaders", "textures", "vaos"];
const ADAPTER_FAMILY = { webgl2: "ADAPTER_FAMILY_OPENGL", webgl1: "ADAPTER_FAMILY_OPENGL", webgpu: "ADAPTER_FAMILY_WEBGPU" };
const INSTALLED_RE = /Installed graphics device '(\w+)'/;
// WebGL reports invalid calls, such as objects of the lost context used after the restore, and
// ANGLE reports draw validation as [.WebGL-0x...]. The engine logs uncaptured WebGPU errors and
// warns about resources it couldn't recreate.
const GPU_ERROR_RE = /WebGL: (?!CONTEXT_LOST_WEBGL)|\[\.WebGL-0x[0-9a-f]+\]|WebGPU uncaptured error|Failed to recreate resource/;
const ENGINE_START = "INFO:ENGINE: Defold Engine ";
// Each engine start on WebGL 1 queries GL_MAX_UNIFORM_BLOCK_SIZE once, which only WebGL 2 has
const KNOWN_GPU_ERRORS = { webgl1: ["WebGL: INVALID_ENUM: getParameter: invalid parameter name"] };

// Records the devices of the page and holds the engine's next requestDevice while a loss lasts.
function webgpuHook() {
    const hook = window.webgpuHook = { devices: 0, current: null, lost: [], uncaptured: [], gate: null, indirectDraws: 0 };
    if (!navigator.gpu) return;
    const requestDevice = GPUAdapter.prototype.requestDevice;
    GPUAdapter.prototype.requestDevice = async function (...args) {
        if (hook.gate) await hook.gate.promise;
        const device = await requestDevice.apply(this, args);
        const index = hook.devices++;
        hook.current = device;
        device.lost.then(info => hook.lost.push({ device: index, reason: info.reason }));
        device.addEventListener("uncapturederror", e => hook.uncaptured.push(String(e.error && e.error.message)));
        return device;
    };
    const drawIndexedIndirect = GPURenderPassEncoder.prototype.drawIndexedIndirect;
    GPURenderPassEncoder.prototype.drawIndexedIndirect = function (...args) {
        hook.indirectDraws++;
        return drawIndexedIndirect.apply(this, args);
    };
    hook.hold = () => {
        let open;
        const promise = new Promise(resolve => { open = resolve; });
        hook.gate = { promise, open };
    };
    hook.release = () => {
        const gate = hook.gate;
        hook.gate = null;
        if (gate) gate.open();
    };
}

const test = base.extend({
    variant: ["webgl2", { option: true, scope: "worker" }],

    bundleUrl: [async ({ variant }, use) => {
        const root = process.env.DEFOLD_GRAPHICS_RESTORE_BUNDLES;
        if (!root)
            throw new Error("Run the CMake target run_test_graphics_restore_browser to build the bundles.");
        const dir = path.resolve(root, variant, "bundle", "graphics_restore");
        const server = createServer(async (request, response) => {
            const name = decodeURIComponent(new URL(request.url, "http://localhost").pathname);
            const file = path.join(dir, name === "/" ? "index.html" : name);
            if (!file.startsWith(dir + path.sep)) {
                response.writeHead(403).end();
                return;
            }
            try {
                const body = await readFile(file);
                response.writeHead(200, { "Content-Type": MIME[path.extname(file)] || "application/octet-stream" }).end(body);
            } catch (error) {
                response.writeHead(404).end(String(error));
            }
        });
        await new Promise((resolve, reject) => {
            server.once("error", reject);
            server.listen(0, "127.0.0.1", resolve);
        });
        try {
            await use(`http://127.0.0.1:${server.address().port}/index.html`);
        } finally {
            await new Promise(resolve => server.close(resolve));
        }
    }, { scope: "worker" }],

    game: async ({ page, bundleUrl, variant }, use, testInfo) => {
        const game = new Game(page, variant);
        try {
            await game.boot(bundleUrl);
            await use(game);
        } finally {
            await testInfo.attach("browser.log", { body: game.console.join("\n"), contentType: "text/plain" });
            await testInfo.attach("events.json", {
                body: JSON.stringify(await page.evaluate(() => window.testbed && window.testbed.events).catch(() => null), null, 1),
                contentType: "application/json"
            });
        }
        expect(game.errors, "Browser errors").toEqual([]);
        const starts = game.console.filter(line => line.includes(ENGINE_START)).length;
        const allowed = new Map((KNOWN_GPU_ERRORS[variant] || []).map(known => [known, starts]));
        expect(game.console.filter(line => {
            if (!GPU_ERROR_RE.test(line)) return false;
            const known = [...allowed.keys()].find(k => line.includes(k) && allowed.get(k) > 0);
            if (known) allowed.set(known, allowed.get(known) - 1);
            return !known;
        }), "Graphics errors").toEqual([]);
        if (variant === "webgpu")
            expect(await page.evaluate(() => window.webgpuHook.uncaptured), "Uncaptured WebGPU errors").toEqual([]);
    }
});

class Game {
    constructor(page, variant) {
        this.page = page;
        this.variant = variant;
        this.console = [];
        this.errors = [];
        page.on("console", message => this.console.push(`[${message.type()}] ${message.text()}`));
        page.on("pageerror", error => this.errors.push(error.stack || String(error)));
        page.on("crash", () => this.errors.push("Browser page crashed"));
    }

    async boot(url) {
        // While step is set, each clock read moves the time forward by step milliseconds
        await this.page.addInitScript(() => {
            const now = performance.now.bind(performance);
            const clock = window.testClock = { step: 0, offset: 0 };
            performance.now = () => now() + (clock.offset += clock.step);
        });
        if (this.variant === "webgpu")
            await this.page.addInitScript(webgpuHook);
        await this.page.goto(url);
        expect((await this.waitScene()).setup_errors, "scene setup errors").toBe("");
        // The last adapter, since the engine falls back to another when one fails to start
        const installed = this.console.map(line => line.match(INSTALLED_RE)).filter(Boolean).pop();
        expect(installed && installed[1], "Installed graphics adapter").toBe(ADAPTER_FAMILY[this.variant]);
        if (this.variant === "webgpu") {
            await this.page.evaluate(() => {
                const hook = window.webgpuHook;
                window.testbed.loseContext = () => { hook.hold(); hook.current.destroy(); };
                window.testbed.restoreContext = () => hook.release();
                window.testbed.isContextLost = () => hook.lost.some(l => l.device === hook.devices - 1 && l.reason === "destroyed");
            });
        } else {
            const webgl2 = await this.page.evaluate(() => {
                const canvas = document.getElementById("canvas");
                const gl = canvas.getContext("webgl2") || canvas.getContext("webgl");
                const ext = gl.getExtension("WEBGL_lose_context");
                window.testbed.loseContext = () => ext.loseContext();
                window.testbed.restoreContext = () => ext.restoreContext();
                window.testbed.isContextLost = () => gl.isContextLost();
                return typeof WebGL2RenderingContext !== "undefined" && gl instanceof WebGL2RenderingContext;
            });
            expect(webgl2, "WebGL 2 context").toBe(this.variant === "webgl2");
        }
        this.layout = await this.command("layout");
        // Glyphs that no text showed at startup, so the dynamic font caches new ones
        this.glyphs = (await this.command("glyphs")).text;
    }

    async waitScene() {
        const handle = await this.page.waitForFunction(() => {
            const state = window.testbed && window.testbed.states["testbed.scene"];
            return state && state.ready && state;
        }, null, { timeout: 60000 });
        return handle.jsonValue();
    }

    eventCount() {
        return this.page.evaluate(() => window.testbed.events.length);
    }

    // Waits for an event emitted after the given event count, with data that has the given fields.
    async waitEvent(name, from, fields = {}) {
        const handle = await this.page.waitForFunction(({ name, from, fields }) => {
            return window.testbed.events.slice(from).find(e => e.name === "testbed." + name
                && Object.entries(fields).every(([k, v]) => e.data[k] === v));
        }, { name, from, fields }, { timeout: 30000 });
        return (await handle.jsonValue()).data;
    }

    async command(name, data = {}) {
        const id = await this.page.evaluate(({ name, data }) => window.testbed.send("testbed." + name, data), { name, data });
        const handle = await this.page.waitForFunction(id => window.testbed.results[id], id, { timeout: 30000 });
        const result = await handle.jsonValue();
        if (!result.ok)
            throw new Error(`command ${name}: ${result.error}`);
        return result.value;
    }

    // Waits for animation frames of the page
    frames(count) {
        return this.page.evaluate(count => new Promise(resolve => {
            let n = 0;
            const tick = () => (++n >= count ? resolve() : requestAnimationFrame(tick));
            requestAnimationFrame(tick);
        }), count);
    }

    async freeze() {
        await this.frames(30);
        await this.command("freeze", { on: true });
        await this.frames(5);
    }

    async screenshot() {
        return decodePng(await this.page.locator("#canvas").screenshot());
    }

    lose() {
        return this.page.evaluate(() => window.testbed.loseContext());
    }

    // The browser itself reports the loss, so the engine didn't react to a loss that never happened
    async expectLost() {
        expect(await this.page.evaluate(() => window.testbed.isContextLost()), "context lost in the browser").toBe(true);
    }

    restore() {
        return this.page.evaluate(() => window.testbed.restoreContext());
    }

    // Loses the WebGL context inside the engine's next call of a function, or the next one with the text in an argument
    loseInside(name, text = "") {
        return this.page.evaluate(({ name, text }) => {
            const canvas = document.getElementById("canvas");
            const gl = canvas.getContext("webgl2") || canvas.getContext("webgl");
            gl[name] = function (...args) {
                if (!gl.isContextLost() && args.some(arg => String(arg).includes(text))) {
                    delete gl[name];
                    window.testbed.loseContext();
                }
                return Object.getPrototypeOf(gl)[name].apply(gl, args);
            };
        }, { name, text });
    }

    async lateModels(load) {
        const from = await this.eventCount();
        await this.command("late_models", { load });
        await this.waitEvent(load ? "late_models.loaded" : "late_models.unloaded", from);
        await this.frames(5);
    }

    // A frame with the late models, which are unloaded again
    async screenshotWithLateModels() {
        const without = await this.screenshot();
        await this.lateModels(true);
        const before = await this.screenshot();
        expect(this.differingCells(without, before), "cells of the late models").toEqual(["late_models"]);
        await this.lateModels(false);
        return before;
    }

    // The objects that Emscripten's WebGL bindings hold, by table
    webglObjects() {
        return this.page.evaluate(tables => Object.fromEntries(tables.map(t => [t, GL[t].filter(Boolean).length])), WEBGL_OBJECT_TABLES);
    }

    // Loses the context, runs whileLost and restores the context; returns the finish data of the reload
    // the restore started.
    async loseAndRestore(whileLost = async () => {}) {
        const before = await this.eventCount();
        await this.lose();
        await this.waitEvent("context.lost", before);
        await this.expectLost();
        await whileLost();
        const lost = await this.eventCount();
        await this.restore();
        await this.waitEvent("context.restored", lost);
        const finish = await this.waitEvent("reload.finish", lost, { source: "restored" });
        await this.frames(5);
        return finish;
    }

    cellRects(exclude) {
        const rects = {};
        for (const [name, c] of Object.entries(this.layout.cells)) {
            if (exclude.has(name)) continue;
            const inset = 2;
            if (name === "gui_new_texture") {
                const half = c.h / 2;
                rects[`${name}.reupload`] = { x: c.x + inset, y: c.y + inset, w: c.w - 2 * inset, h: half - 2 * inset };
                rects[`${name}.control`] = { x: c.x + inset, y: c.y + half + inset, w: c.w - 2 * inset, h: half - 2 * inset };
            } else {
                rects[name] = { x: c.x + inset, y: c.y + inset, w: c.w - 2 * inset, h: c.h - 2 * inset };
            }
        }
        return rects;
    }

    differingCells(before, after, { exclude = new Set(), tolerance = CELL_TOLERANCE } = {}) {
        const out = [];
        for (const [name, rect] of Object.entries(this.cellRects(exclude)))
            if (differingFraction(before, after, rect, tolerance) > CELL_BAD_FRACTION) out.push(name);
        return out.sort();
    }

    async expectRestored(before, label) {
        const reuploadErrors = await this.page.evaluate(() => ["scene", "gui"].map(name => window.testbed.states["testbed." + name].reupload_errors));
        expect(reuploadErrors, `${label}: runtime texture re-upload errors (scene, gui)`).toEqual([0, 0]);
        const after = await this.screenshot();
        const differing = this.differingCells(before, after);
        expect(differing.filter(name => !NOT_REUPLOADED.has(name)), `${label}: cells that differ from the frame before the loss`).toEqual([]);
        // The textures the game doesn't upload again must not keep their content through the loss
        expect(differing.filter(name => NOT_REUPLOADED.has(name)).sort(), `${label}: textures lost by design`).toEqual([...NOT_REUPLOADED].sort());
    }
}

function expectCompleteReload(finish) {
    expect(finish.done, "resources reloaded").toBe(finish.total);
    expect(finish.ordered, "progress in order and within the total").toBe(true);
    expect(finish.hook_errors, "finish callback errors").toBe("");
}

// Every cell is drawn as before the loss once the restore has finished: the engine recreated each
// resource kind from its source, and the game re-uploaded its runtime textures after the reload. Guards against resources that are skipped or recreated without their data or state.
test("@smoke restores every cell after a context loss", async ({ game }) => {
    await game.freeze();
    const before = await game.screenshot();
    expectCompleteReload(await game.loseAndRestore());
    await game.expectRestored(before, "after the loss");
});

// WebGPU culls instanced models in a compute shader and draws them indirectly, and the smoke test compares their
// cell. Guards against that cell silently falling back to CPU culling, which would leave the GPU path untested.
test("draws instanced models indirectly before and after a loss", async ({ game, page, variant }) => {
    test.skip(variant !== "webgpu", "only WebGPU draws instanced models indirectly in the browser");
    const countIndirectDraws = async () => {
        await page.evaluate(() => { window.webgpuHook.indirectDraws = 0; });
        await game.frames(3);
        return page.evaluate(() => window.webgpuHook.indirectDraws);
    };
    await game.freeze();
    expect(await countIndirectDraws(), "indirect draws before the loss").toBeGreaterThan(0);
    expectCompleteReload(await game.loseAndRestore());
    expect(await countIndirectDraws(), "indirect draws after the restore").toBeGreaterThan(0);
});

// Later losses restore as well as the first one. Guards against state kept from the previous
// context, such as handles, caches or versions that are only reset once.
test("restores after repeated context losses", async ({ game }) => {
    await game.freeze();
    const before = await game.screenshot();
    for (let i = 0; i < 3; i++)
        expectCompleteReload(await game.loseAndRestore());
    await game.expectRestored(before, "after three losses");
});

// Each loss replaces the objects in the tables of Emscripten's WebGL bindings instead of adding to them. Guards
// against tables that keep the objects of every lost context, or those created while the context was lost.
test("keeps no WebGL objects of lost contexts", async ({ game, variant }) => {
    test.skip(variant === "webgpu", "the tables belong to the WebGL bindings");
    await game.freeze();
    expectCompleteReload(await game.loseAndRestore());
    const restored = await game.webglObjects();
    for (const table of ["buffers", "programs", "shaders", "textures"])
        expect(restored[table], `restored ${table}`).toBeGreaterThan(0);
    for (let i = 0; i < 3; i++)
        expectCompleteReload(await game.loseAndRestore(() => game.command("create_texture")));
    expect(await game.webglObjects(), "WebGL objects after more losses").toEqual(restored);
});

// render.reload_resources() called while the context is lost fails with an error, and the reload
// started by the restore still completes. Guards against a reload that runs on a lost context.
test("rejects a reload while the context is lost", async ({ game }) => {
    await game.freeze();
    const before = await game.screenshot();
    await game.command("render.config", { reload_while_lost: true });
    const from = await game.eventCount();
    expectCompleteReload(await game.loseAndRestore());
    const rejected = await game.waitEvent("reload.while_lost", from);
    expect(rejected.ok).toBe(false);
    expect(rejected.error).toContain("must be called after render.CONTEXT_EVENT_CONTEXT_RESTORED");
    await game.expectRestored(before, "after the rejected reload");
});

// A loss in the middle of a reload cancels it without its finish callback, and the reload started by the
// restore recreates everything. Guards against a cancelled reload that finishes later or leaves
// resources half restored.
test("restores after a loss in the middle of a reload", async ({ game, page }) => {
    await game.freeze();
    const before = await game.screenshot();
    // Every clock read passes the reload's time budget of a frame, so each frame recreates one
    // resource on any machine
    await page.evaluate(() => { window.testClock.step = 5; });
    await game.command("render.config", { lose_at_progress: 3 });
    const from = await game.eventCount();
    const started = await game.command("reload", { source: "command" });
    await game.waitEvent("reload.lose_requested", from, { id: started.id });
    await game.waitEvent("context.lost", from);
    await game.expectLost();
    const cancelled = await game.waitEvent("reload.cancelled", from, { id: started.id });
    expect(cancelled.done).toBeLessThan(cancelled.total);
    const lost = await game.eventCount();
    await game.restore();
    expectCompleteReload(await game.waitEvent("reload.finish", lost, { source: "restored" }));
    await page.evaluate(() => { window.testClock.step = 0; });
    await game.frames(5);
    const finishes = await page.evaluate(({ from, id }) => window.testbed.events.slice(from)
        .filter(e => e.name === "testbed.reload.finish" && e.data.id === id).length, { from, id: started.id });
    expect(finishes, "finish callbacks of the cancelled reload").toBe(0);
    await game.expectRestored(before, "after the loss during a reload");
});

// The game creates and resizes render targets after the restore, before it starts the reload some frames later, and
// the engine uploads the pose texture of the skinned model meanwhile. Guards against a restored context that is
// unusable until the reload, e.g. without its WebGL extensions.
test("restores when the reload starts some frames after the restore", async ({ game }) => {
    await game.freeze();
    const before = await game.screenshot();
    await game.command("render.config", { hold_reload: true });
    const from = await game.eventCount();
    await game.lose();
    await game.waitEvent("context.lost", from);
    await game.expectLost();
    await game.restore();
    await game.waitEvent("context.restored", from);
    await game.frames(10);
    await game.command("release_reload");
    expectCompleteReload(await game.waitEvent("reload.finish", from, { source: "restored" }));
    await game.frames(5);
    await game.expectRestored(before, "after the delayed reload");
});

// A context lost while a program is created, before it compiled or while its uniforms are queried, leaves a program
// that the restore completes. Guards against models that fail to load or miss their constants after such a loss.
for (const name of ["compileShader", "getActiveUniform"]) {
    test(`restores a program that was created during the loss, in ${name}`, async ({ game, variant }) => {
        test.skip(variant === "webgpu", "loses the context inside a WebGL function");
        await game.freeze();
        const before = await game.screenshotWithLateModels();
        const from = await game.eventCount();
        await game.loseInside(name);
        await game.lateModels(true);
        await game.waitEvent("context.lost", from);
        await game.expectLost();
        await game.restore();
        expectCompleteReload(await game.waitEvent("reload.finish", from, { source: "restored" }));
        await game.frames(5);
        await game.expectRestored(before, "after the loss during the creation");
    });
}

// A material created from a program whose reload was interrupted by another loss gets its constants. Guards against
// programs that stay without their uniforms until the next reload.
test("restores a material that was created after a loss during the reload of its program", async ({ game, variant }) => {
    test.skip(variant === "webgpu", "loses the context inside a WebGL function");
    await game.freeze();
    const before = await game.screenshotWithLateModels();
    const from = await game.eventCount();
    await game.lose();
    await game.waitEvent("context.lost", from);
    // cb_color is a constant of the program that one of the late models shares with the scene
    await game.loseInside("shaderSource", "cb_color");
    await game.restore();
    const restored = (await game.waitEvent("context.restored", from)).count;
    await game.waitEvent("context.lost", from, { count: restored + 1 });
    await game.expectLost();
    await game.lateModels(true);
    const lost = await game.eventCount();
    await game.restore();
    expectCompleteReload(await game.waitEvent("reload.finish", lost, { source: "restored" }));
    await game.frames(5);
    await game.expectRestored(before, "after the loss during a program reload");
});

// sys.reboot() while the context is lost waits for the restore before it creates the new engine,
// and the new engine gets the reboot arguments. Guards against an engine created on a lost context
// and against reboot arguments that are dropped on the web.
test("reboots after the restore when rebooted while the context is lost", async ({ game, variant }) => {
    test.skip(variant === "webgpu", "the deferred reboot waits for the WebGL context");
    await game.freeze();
    const before = await game.screenshot();
    const from = await game.eventCount();
    await game.lose();
    await game.waitEvent("context.lost", from);
    await game.expectLost();
    await game.command("reboot", { arg: "after-loss" });
    await expect.poll(() => game.console.some(line => line.includes("Rebooting once the graphics context is restored"))).toBe(true);
    await game.frames(60);
    const lost = await game.eventCount();
    expect(await game.page.evaluate(from => window.testbed.events.slice(from).filter(e => e.name === "testbed.controller.init").length, from),
        "engines started while the context is lost").toBe(0);
    await game.restore();
    const boot = await game.waitEvent("controller.init", lost);
    expect(boot.reboot_arg).toBe("after-loss");
    expect((await game.waitEvent("scene.ready", lost)).setup_errors, "scene setup errors").toBe("");
    await game.command("glyphs", { text: game.glyphs });
    await game.freeze();
    // The new engine draws as the old one did before the loss, its runtime textures included
    const after = await game.screenshot();
    expect(game.differingCells(before, after, { exclude: RANDOM_CELLS, tolerance: REBOOT_CELL_TOLERANCE }), "cells that differ from the frame before the loss").toEqual([]);
});
