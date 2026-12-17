-- PCSX-Redux script: drives the OpenGW PS1 test with scripted pad input,
-- saves raw screenshots, then quits.
--
--   pcsx-redux -no-ui -run -fastboot -interpreter -softgpu -gpudrawtiming \
--     -bios openbios.bin -loadexe build/opengw.exe -dofile tools/autotest.lua
--
-- Set OPENGW_SHOTS to choose the output folder (default: shots).
-- Screenshots are raw: <name>.raw plus <name>.txt with "width height bpp".
-- tools/raw2png.py turns them into PNGs.

local outdir = os.getenv('OPENGW_SHOTS') or 'shots'

-- Button bit numbers in the PS1 pad word.
local B = {
    SELECT = 0, START = 3, UP = 4, RIGHT = 5, DOWN = 6, LEFT = 7,
    L1 = 10, R1 = 11, TRIANGLE = 12, CIRCLE = 13, CROSS = 14, SQUARE = 15,
}

local pad = PCSX.SIO0.slots[1].pads[1]

-- { first frame, last frame, buttons held }
local holds = {
    { 140, 260, { 'RIGHT', 'DOWN', 'TRIANGLE' } },  -- move and fire up
    { 262, 263, { 'R1' } },                         -- bomb
    { 300, 420, { 'LEFT', 'CIRCLE', 'CROSS' } },    -- move left, fire down-right
    { 430, 431, { 'L1' } },                         -- passes 2 -> 3
    { 436, 437, { 'L1' } },                         -- passes 3 -> 4
    { 440, 560, { 'UP', 'SQUARE' } },               -- stress: 4 passes + firing
    { 470, 471, { 'R1' } },                         -- bomb during stress
}

local shots = {
    [130] = '01_start',
    [240] = '02_move_fire',
    [272] = '03_bomb',
    [292] = '04_bomb_wave',
    [400] = '05_fire_diagonal',
    [484] = '06_stress_4passes_bomb',
    [555] = '07_stress_4passes',
}

local QUIT_FRAME = 570
local frame = 0

local function save(name)
    local ss = PCSX.GPU.takeScreenShot()
    local f = Support.File.open(outdir .. '/' .. name .. '.raw', 'TRUNCATE')
    f:writeMoveSlice(ss.data)
    f:close()
    local meta = io.open(outdir .. '/' .. name .. '.txt', 'w')
    meta:write(string.format('%d %d %d\n', ss.width, ss.height, ss.bpp == 0 and 16 or 24))
    meta:close()
    print(string.format('shot %s %dx%d fps=%.2f', name, ss.width, ss.height, PCSX.GPU.getGuestFPS()))
end

listener = PCSX.Events.createEventListener('GPU::Vsync', function()
    frame = frame + 1

    for _, b in pairs(B) do pad.clearOverride(b) end
    for _, h in ipairs(holds) do
        if frame >= h[1] and frame <= h[2] then
            for _, name in ipairs(h[3]) do pad.setOverride(B[name]) end
        end
    end

    if shots[frame] then save(shots[frame]) end
    if frame >= QUIT_FRAME then PCSX.quit(0) end
end)
