-- Grid of 160x160 cells over the 1120x640 window. Each cell shows one restored resource type,
-- except gui_box (atlas and GUI white texture), label_bitmap (glyphs and font effect texture) and
-- runtime_texture_reupload (a texture and, except on WebGL 1, the pages of a texture array);
-- the skinned model's bent arm reaches into the next cell.
-- The harness reads the rects (top-left window pixels) with the "layout" command.

local M = {}

M.W, M.H = 1120, 640
M.CELL = 160

-- name -> {col, row}; row 0 is the top row
M.cells = {
    sprite                   = { 0, 0 },
    tilemap                  = { 1, 0 },
    particlefx               = { 2, 0 },
    label_bitmap             = { 3, 0 },
    label_df                 = { 4, 0 },
    label_dynamic            = { 5, 0 },
    model_instanced          = { 6, 0 },

    model_static             = { 0, 1 },
    model_skinned            = { 1, 1 },
    model_attr               = { 2, 1 },
    mesh_local               = { 3, 1 },
    mesh_runtime_buffer      = { 4, 1 },
    material_p1              = { 5, 1 },
    model_attr_passes        = { 6, 1 },

    constant_buffer          = { 0, 2 },
    rt_resource              = { 1, 2 },
    rt_runtime               = { 2, 2 },
    runtime_texture_reupload = { 3, 2 },
    runtime_texture_control  = { 4, 2 },
    file_texture             = { 5, 2 },
    runtime_texture_filter   = { 6, 2 },

    gui_box                  = { 0, 3 },
    gui_text                 = { 1, 3 },
    gui_pie                  = { 2, 3 },
    gui_particlefx           = { 3, 3 },
    gui_new_texture          = { 4, 3 },
    gui_text_dynamic         = { 5, 3 },
    late_models              = { 6, 3 },
}

-- World-space (bottom-left origin) centre of a cell
function M.center(name)
    local c = M.cells[name]
    return vmath.vector3(c[1] * M.CELL + M.CELL / 2, M.H - (c[2] * M.CELL + M.CELL / 2), 0)
end

function M.export()
    local out = { width = M.W, height = M.H, cell = M.CELL, cells = {} }
    for name, c in pairs(M.cells) do
        out.cells[name] = { x = c[1] * M.CELL, y = c[2] * M.CELL, w = M.CELL, h = M.CELL, col = c[1], row = c[2] }
    end
    return out
end

return M
