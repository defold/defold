
/**
 *  Profiler implementation that uses Performance API in browser.
 */
var LibraryDmProfile = {
    $DefoldProfiler__deps: ['free', '$UTF8ToString'],
    $DefoldProfiler: {
        threads: new Map(),
        enablePerformanceTimeline: false,
        // The shared property registry outlives individual CPU sample trees.
        properties: [],
        rootProperty: {},
        createProperty: function(type, name, desc, defaultValue, flags, idx, parent_idx) {
            const property = { idx, name, desc, type, defaultValue, flags, nameStr: UTF8ToString(name) };
            this.properties[idx] = property;
            const parent = parent_idx === -1 ? this.rootProperty : this.properties[parent_idx];
            if(parent.lastChild)
                parent.lastChild.nextSibling = property;
            else
                parent.firstChild = property;
            parent.lastChild = property;
            return idx;
        },
        addProperty: function(idx, v) {
            const property = this.properties[idx];
            property.value = (property.value === undefined ? property.defaultValue : property.value) + v;
        },
        snapshotProperties: function(parent, heap) {
            const result = {};
            // A numeric property can also have children, e.g. Current and its Lua heap.
            if(parent.value !== undefined)
                result.value = parent.value;
            // Heap scope names are supplied by extensions and can include "value" or "__proto__".
            const memory = !heap && parent.nameStr === "rmtp_Memory";
            let children = result;
            if(heap && parent.firstChild) {
                children = Object.create(null);
                result.children = children;
            }
            for(let p = parent.firstChild; p; p = p.nextSibling) {
                if(memory && p.value === undefined)
                    continue;
                const scope = heap || (memory && p.nameStr === "rmtp_Tracked");
                if(p.firstChild || scope) {
                    children[p.nameStr] = this.snapshotProperties(p, scope);
                } else if(p.value !== undefined)
                    children[p.nameStr] = p.value;
                if((p.flags & 1) && p.value !== undefined) // PROFILE_PROPERTY_FRAME_RESET
                    p.value = p.defaultValue;
            }
            return result;
        },
        getThread: function(thread_id) {
            let thread = this.threads.get(thread_id);
            if(!thread) {
                const rootMark = { idx: 0, nameStr: "root" };
                thread = { rootMark: rootMark, currentMark: rootMark, marks: [], idxMark: 0, firstMarkId: 1 };
                this.threads.set(thread_id, thread);
            }
            return thread;
        },
        getMark: function(thread_id, idx) {
            const thread = this.getThread(thread_id);
            // Slots above the last issued id can still hold records from the previous frame.
            if(idx <= thread.idxMark)
                return thread.marks[idx - thread.firstMarkId];
        },
        freeMarkNames: function(thread, first) {
            for(let i = first; i < thread.marks.length; ++i) {
                if(thread.marks[i].namePtr)
                    _free(thread.marks[i].namePtr);
            }
        }
    },
    dmProfileJSInit: function(enablePerformanceTimeline) {
        if(typeof performance === 'undefined')
            return false;
        DefoldProfiler.enablePerformanceTimeline = enablePerformanceTimeline;
        return true;
    },
    dmProfileJSReset: function(thread_id) {
        const thread = DefoldProfiler.getThread(thread_id);
        if(DefoldProfiler.enablePerformanceTimeline && performance.endMeasure) {
            for(let mark = thread.currentMark; mark && mark != thread.rootMark; mark = mark.parent)
                performance.endMeasure(mark.nameStr);
        }
        thread.currentMark = thread.rootMark;
        thread.rootMark.firstChild = thread.rootMark.lastChild = undefined;
        // Keep the last frame's slots for reuse. Mark ids still advance each frame.
        const count = thread.idxMark - thread.firstMarkId + 1;
        DefoldProfiler.freeMarkNames(thread, count);
        thread.marks.length = count;
        thread.firstMarkId = thread.idxMark + 1;
    },
    dmProfileJSThreadExited__deps: ['dmProfileJSReset'],
    dmProfileJSThreadExited: function(thread_id) {
        const thread = DefoldProfiler.threads.get(thread_id);
        if(!thread)
            return;
        _dmProfileJSReset(thread_id);
        DefoldProfiler.freeMarkNames(thread, 0);
        DefoldProfiler.threads.delete(thread_id);
    },
    dmProfileJSFinalize__deps: ['dmProfileJSThreadExited'],
    dmProfileJSFinalize: function() {
        for(const thread_id of DefoldProfiler.threads.keys())
            _dmProfileJSThreadExited(thread_id);
        DefoldProfiler.properties.length = 0;
        DefoldProfiler.rootProperty = {};
    },
    dmProfileJSEndFrame: function() {
        if(!DefoldProfiler.enablePerformanceTimeline)
            return;
        const root = DefoldProfiler.rootProperty;
        const detail = root.firstChild ? DefoldProfiler.snapshotProperties(root) : undefined;
        performance.mark("frame", { detail });
    },
    dmProfileJSBeginMark: function(thread_id, name, hashLo, hashHi) {
        const thread = DefoldProfiler.getThread(thread_id);
        let mark;
        const hasHash = hashLo !== 0 || hashHi !== 0;
        let label;
        for(let m = thread.currentMark.firstChild; m; m = m.nextSibling) {
            if(m.name !== name)
                continue;
            // A caller can reuse a scratch buffer or supply a hash on only some calls.
            if(hasHash && (m.hashLo !== 0 || m.hashHi !== 0)) {
                if(m.hashLo !== hashLo || m.hashHi !== hashHi)
                    continue;
            } else {
                if(label === undefined)
                    label = UTF8ToString(name);
                if(m.nameStr !== label)
                    continue;
            }
            mark = m;
            break;
        }
        if(mark) {
            ++mark.calls;
        } else {
            const idx = ++thread.idxMark;
            const slot = idx - thread.firstMarkId;
            mark = thread.marks[slot];
            if(!mark) {
                mark = { begins: [], measures: [] };
                thread.marks[slot] = mark;
            } else {
                if(mark.namePtr) {
                    _free(mark.namePtr);
                    mark.namePtr = 0;
                }
                mark.begins.length = 0;
                mark.measures.length = 0;
                mark.firstChild = undefined;
                mark.lastChild = undefined;
                mark.nextSibling = undefined;
            }
            if(label !== undefined)
                mark.nameStr = label;
            else if(!hasHash || mark.hashLo !== hashLo || mark.hashHi !== hashHi)
                mark.nameStr = UTF8ToString(name);
            mark.hashLo = hashLo;
            mark.hashHi = hashHi;
            mark.idx = idx;
            mark.name = name;
            mark.calls = 1;
            mark.parent = thread.currentMark;
            if(mark.parent.firstChild)
                mark.parent.lastChild = mark.parent.lastChild.nextSibling = mark;
            else
                mark.parent.firstChild = mark.parent.lastChild = mark;
        }
        if(DefoldProfiler.enablePerformanceTimeline) {
            if(performance.beginMeasure)
                performance.beginMeasure(mark.nameStr);
        } else {
            mark.begins.push(performance.now());
        }
        thread.currentMark = mark;
        return mark.idx;
    },
    dmProfileJSEndMark: function(thread_id) {
        const thread = DefoldProfiler.getThread(thread_id);
        const mark = thread.currentMark;
        if(!mark || mark == thread.rootMark)
            return true;
        if(DefoldProfiler.enablePerformanceTimeline) {
            if(performance.endMeasure) {
                performance.endMeasure(mark.nameStr);
            } else {
                mark.measures.push(performance.measure(mark.nameStr, { start: mark.begins.pop() }));
            }
        } else {
            const startTime = mark.begins.pop(), endTime = performance.now();
            mark.measures.push({ startTime, endTime, duration: endTime - startTime });
        }
        thread.currentMark = mark.parent;
        return thread.currentMark === thread.rootMark;
    },
    dmProfileJSFirstChild: function(thread_id, idx) {
        const mark = idx ? DefoldProfiler.getMark(thread_id, idx) : DefoldProfiler.getThread(thread_id).rootMark;
        if(mark.firstChild)
            return mark.firstChild.idx;
        return -1;
    },
    dmProfileJSNextSibling: function(thread_id, idx) {
        const mark = DefoldProfiler.getMark(thread_id, idx);
        if(mark.nextSibling)
            return mark.nextSibling.idx;
        return -1;
    },
    dmProfileJSGetName__deps: ['$stringToNewUTF8'],
    dmProfileJSGetName: function(thread_id, idx) {
        const mark = DefoldProfiler.getMark(thread_id, idx);
        // Allocate only for C accessors; the copy lives until this record is recycled or released.
        if(!mark.namePtr)
            mark.namePtr = stringToNewUTF8(mark.nameStr);
        return mark.namePtr;
    },
    dmProfileJSGetStart: function(thread_id, idx) {
        const mark = DefoldProfiler.getMark(thread_id, idx);
        if(mark.measures.length)
            return mark.measures[0].startTime;
        return 0;
    },
    dmProfileJSGetDuration: function(thread_id, idx) {
        const mark = DefoldProfiler.getMark(thread_id, idx);
        let duration = 0;
        for(let m of mark.measures)
            duration += m.duration;
        return duration;
    },
    dmProfileJSGetSelfDuration: function(thread_id, idx) {
        const mark = DefoldProfiler.getMark(thread_id, idx);
        let duration = 0;
        for(let m of mark.measures)
            duration += m.duration;
        for(let c = mark.firstChild; c; c = c.nextSibling) {
            for(let m of c.measures)
                duration -= m.duration;
        }
        return duration;
    },
    dmProfileJSGetCallCount: function(thread_id, idx) {
        const mark = DefoldProfiler.getMark(thread_id, idx);
        return mark.calls;
    },
    dmProfileJSFirstProperty: function(idx) {
        const child = (idx ? DefoldProfiler.properties[idx] : DefoldProfiler.rootProperty).firstChild;
        return child ? child.idx : -1;
    },
    dmProfileJSNextProperty: function(idx) {
        const sibling = DefoldProfiler.properties[idx].nextSibling;
        return sibling ? sibling.idx : -1;
    },
    dmProfileJSGetPropertyDescription: function(idx) {
        return DefoldProfiler.properties[idx].desc;
    },
    dmProfileJSGetPropertyName: function(idx) {
        return DefoldProfiler.properties[idx].name;
    },
    dmProfileJSGetPropertyType: function(idx) {
        return DefoldProfiler.properties[idx].type;
    },
    dmProfileJSGetPropertyFlags: function(idx) {
        return DefoldProfiler.properties[idx].flags;
    },
    dmProfileJSCreatePropertyGroup: function(type, name, desc, idx, parent_idx) {
        return DefoldProfiler.createProperty(type, name, desc, undefined, 0, idx, parent_idx);
    },
    dmProfileJSCreatePropertyBool: function(type, name, desc, v, flags, idx, parent_idx) {
        return DefoldProfiler.createProperty(type, name, desc, v, flags, idx, parent_idx);
    },
    dmProfileJSCreatePropertyS32: function(type, name, desc, v, flags, idx, parent_idx) {
        return DefoldProfiler.createProperty(type, name, desc, v, flags, idx, parent_idx);
    },
    dmProfileJSCreatePropertyU32: function(type, name, desc, v, flags, idx, parent_idx) {
        return DefoldProfiler.createProperty(type, name, desc, v, flags, idx, parent_idx);
    },
    dmProfileJSCreatePropertyF32: function(type, name, desc, v, flags, idx, parent_idx) {
        return DefoldProfiler.createProperty(type, name, desc, v, flags, idx, parent_idx);
    },
    dmProfileJSCreatePropertyS64: function(type, name, desc, v, flags, idx, parent_idx) {
        return DefoldProfiler.createProperty(type, name, desc, v, flags, idx, parent_idx);
    },
    dmProfileJSCreatePropertyU64: function(type, name, desc, v, flags, idx, parent_idx) {
        return DefoldProfiler.createProperty(type, name, desc, v, flags, idx, parent_idx);
    },
    dmProfileJSCreatePropertyF64: function(type, name, desc, v, flags, idx, parent_idx) {
        return DefoldProfiler.createProperty(type, name, desc, v, flags, idx, parent_idx);
    },
    dmProfileJSSetPropertyBool: function(idx, v) {
        DefoldProfiler.properties[idx].value = v;
    },
    dmProfileJSSetPropertyS32: function(idx, v) {
        DefoldProfiler.properties[idx].value = v;
    },
    dmProfileJSSetPropertyU32: function(idx, v) {
        DefoldProfiler.properties[idx].value = v;
    },
    dmProfileJSSetPropertyF32: function(idx, v) {
        DefoldProfiler.properties[idx].value = v;
    },
    dmProfileJSSetPropertyS64: function(idx, v) {
        DefoldProfiler.properties[idx].value = v;
    },
    dmProfileJSSetPropertyU64: function(idx, v) {
        DefoldProfiler.properties[idx].value = v;
    },
    dmProfileJSSetPropertyF64: function(idx, v) {
        DefoldProfiler.properties[idx].value = v;
    },
    dmProfileJSAddPropertyS32: function(idx, v) {
        DefoldProfiler.addProperty(idx, v);
    },
    dmProfileJSAddPropertyU32: function(idx, v) {
        DefoldProfiler.addProperty(idx, v);
    },
    dmProfileJSAddPropertyF32: function(idx, v) {
        DefoldProfiler.addProperty(idx, v);
    },
    dmProfileJSAddPropertyS64: function(idx, v) {
        DefoldProfiler.addProperty(idx, v);
    },
    dmProfileJSAddPropertyU64: function(idx, v) {
        DefoldProfiler.addProperty(idx, v);
    },
    dmProfileJSAddPropertyF64: function(idx, v) {
        DefoldProfiler.addProperty(idx, v);
    },
    dmProfileJSResetProperty: function(idx) {
        const property = DefoldProfiler.properties[idx];
        // A reboot can leave a registered breakdown without a source in the new project.
        if(property.defaultValue === undefined && property.nameStr === "rmtp_Memory") {
            for(let p = property.firstChild; p; p = p.nextSibling)
                p.value = undefined;
        }
        property.value = property.defaultValue;
    },
};
autoAddDeps(LibraryDmProfile, '$DefoldProfiler');
addToLibrary(LibraryDmProfile);
