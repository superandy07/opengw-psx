-- PCSX-Redux script: plays OpenGW for PS1 with scripted digital-pad input,
-- logs performance from the game's perf_stats block, saves screenshots and
-- quits.
--
--   OPENGW_STATS_ADDR=0x$(mipsel-none-elf-nm build/opengw.elf | awk '/ perf_stats$/{print $1}') \
--   OPENGW_SHOTS=shots pcsx-redux -no-ui -run -fastboot -interpreter -softgpu \
--     -gpudrawtiming -bios openbios.bin -loadexe build/opengw.exe \
--     -dofile tools/game_test.lua
--
-- Phase 1 (frames 0-1500): normal play, wandering and firing in turn. At
-- frame 250 a snake, a black hole and a repulsor are spawned nearby.
-- Phase 2 (1500-4500): stress test. Invincible, spawn index raised to 20+,
-- so the screen fills with waves.

local ffi = require('ffi')
local outdir = os.getenv('OPENGW_SHOTS') or 'shots'
local stats_addr = tonumber(os.getenv('OPENGW_STATS_ADDR') or '0')
-- With -interpreter, OPENGW_PROF=file profiles the stress phase alone.
local prof_out = os.getenv('OPENGW_PROF')
-- The game starts in the tilted 3D view; OPENGW_VIEW=top or flat switches
-- view at frames 229-241 (OPENGW_FLAT=1 = flat). OPENGW_QUIT=n stops early.
local view = os.getenv('OPENGW_VIEW') or 'tilt'
if os.getenv('OPENGW_FLAT') == '1' then view = 'flat' end
local view_presses = ({ tilt = 0, top = 1, flat = 2 })[view] or 0
-- OPENGW_WEAPON=2 or 3 starts on that weapon (L2 + cross steps through them).
local start_weapon = tonumber(os.getenv('OPENGW_WEAPON') or '1')
-- OPENGW_SOUND_ADDR (the address of sound_stats) adds voice counts to the log.
local sound_addr = tonumber(os.getenv('OPENGW_SOUND_ADDR') or '0')
-- OPENGW_MUSIC_ADDR (music_stats) adds the CD audio state.
local music_addr = tonumber(os.getenv('OPENGW_MUSIC_ADDR') or '0')
local function sound_stats()
    local out = ''
    if sound_addr ~= 0 then
        local m = ffi.cast('int32_t*', PCSX.getMemPtr() + bit.band(sound_addr, 0x1fffff))
        out = string.format(' voices=%2d peak=%2d sfx=%d', m[0], m[1], m[2])
    end
    if music_addr ~= 0 then
        local m = ffi.cast('int32_t*', PCSX.getMemPtr() + bit.band(music_addr, 0x1fffff))
        out = out .. string.format(' cd: tracks=%d track=%d loops=%d start2=%d start3=%d play=%d', m[0], m[1], m[2], m[3], m[4], m[5])
    end
    return out
end

local B = {
    SELECT = 0, START = 3, UP = 4, RIGHT = 5, DOWN = 6, LEFT = 7,
    L2 = 8, R2 = 9, L1 = 10, R1 = 11, TRIANGLE = 12, CIRCLE = 13, CROSS = 14, SQUARE = 15,
}
local pad = PCSX.SIO0.slots[1].pads[1]

local FIELDS = { 'magic', 'frame', 'cpu', 'gpu', 'update', 'grid', 'draw', 'enemies',
                 'particles', 'lines', 'index', 'dropped', 'score', 'lives', 'player_state', 'mode',
                 'weapon', 'bullets', 'ticks' }

local function stats()
    if stats_addr == 0 then return nil end
    local mem = ffi.cast('int32_t*', PCSX.getMemPtr() + bit.band(stats_addr, 0x1fffff))
    local s = {}
    for i, name in ipairs(FIELDS) do s[name] = mem[i - 1] end
    if s.magic ~= 0x4f47574f then return nil end
    return s
end

local MOVES = {
    { 'UP' }, { 'UP', 'RIGHT' }, { 'RIGHT' }, { 'DOWN', 'RIGHT' },
    { 'DOWN' }, { 'DOWN', 'LEFT' }, { 'LEFT' }, { 'UP', 'LEFT' },
}
local AIMS = {
    { 'TRIANGLE' }, { 'TRIANGLE', 'CIRCLE' }, { 'CIRCLE' }, { 'CROSS', 'CIRCLE' },
    { 'CROSS' }, { 'CROSS', 'SQUARE' }, { 'SQUARE' }, { 'TRIANGLE', 'SQUARE' },
}

local shots = {
    [300] = '01_specials', [420] = '02_specials', [700] = '03_play', [905] = '04_bomb', [1200] = '05_play_late',
    [1800] = '06_stress', [2400] = '07_stress', [3000] = '08_stress',
    [3600] = '09_stress', [4200] = '10_stress',
}
local QUIT = tonumber(os.getenv('OPENGW_QUIT') or '4500')

local frame = 0
local vsyncs, started = 0, false
local press = {}       -- buttons to press briefly: list of names
local press_left = 0
local last_step = 0
local peak = { cpu = 0, enemies = 0 }
local popup_shot_at = nil

local function pct(lines) return math.floor(lines * 100 / 263) end

local function save(name)
    local ss = PCSX.GPU.takeScreenShot()
    local f = Support.File.open(outdir .. '/' .. name .. '.raw', 'TRUNCATE')
    f:writeMoveSlice(ss.data)
    f:close()
    local meta = io.open(outdir .. '/' .. name .. '.txt', 'w')
    meta:write(string.format('%d %d %d\n', ss.width, ss.height, ss.bpp == 0 and 16 or 24))
    meta:close()
end

listener = PCSX.Events.createEventListener('GPU::Vsync', function()
    local s = stats()
    for _, b in pairs(B) do pad.clearOverride(b) end

    -- The clock below starts with the game: press START on the title screen.
    -- Later on, a high score asks for initials: START takes what's there.
    vsyncs = vsyncs + 1
    if not s then return end
    if not started or s.mode >= 3 then
        if s.mode < 3 and vsyncs > 60 then
            started = true
            last_step = s.frame
        else
            if s.mode >= 3 and vsyncs % 40 < 5 then pad.setOverride(B.START) end
            if not started then return end
        end
    end
    frame = frame + 1
    local held = {}

    -- Movement and aim change on different periods so the paths vary.
    -- No other buttons around the debug presses, so each press is a clean edge.
    if frame > 60 and not (frame >= 1490 and frame < 1590) and not (frame >= 240 and frame < 262)
       and not (frame >= 195 and frame < 248) then
        for _, b in ipairs(MOVES[(math.floor(frame / 90) % 8) + 1]) do held[#held + 1] = b end
        for _, b in ipairs(AIMS[(math.floor(frame / 37) % 8) + 1]) do held[#held + 1] = b end
    end

    if frame == 100 then press = { 'SELECT' } end                       -- perf readout
    if frame == 900 or (frame > 1500 and frame % 600 == 0) then press = { 'R1' } end

    if s and s.mode == 2 and frame % 120 == 0 then press = { 'START' } end  -- game over: restart

    if frame == 250 or frame == 1575 then press = { 'L2', 'CIRCLE' } end  -- snake, black hole, repulsor
    -- L2 + square: tilted -> top-down -> flat
    if frame == 229 and view_presses >= 1 then press = { 'L2', 'SQUARE' } end
    if frame == 241 and view_presses >= 2 then press = { 'L2', 'SQUARE' } end
    if frame == 205 and start_weapon >= 2 then press = { 'L2', 'CROSS' } end  -- next weapon
    if frame == 217 and start_weapon >= 3 then press = { 'L2', 'CROSS' } end
    if frame == 1500 then press = { 'L2', 'R2' } end                     -- invincible
    for _, f in ipairs({ 1512, 1524, 1536, 1548, 1560 }) do
        if frame == f then press = { 'L2', 'TRIANGLE' } end              -- index +4
    end

    -- Hold presses for 5 frames: the game can drop frames, and must see the
    -- button down for at least one of its own frames.
    if #press > 0 then
        if press_left == 0 then press_left = 5 end
        held = {}
        for _, b in ipairs(press) do held[#held + 1] = b end
        press_left = press_left - 1
        if press_left == 0 then press = {} end
    end
    for _, b in ipairs(held) do pad.setOverride(B[b]) end

    if s then
        if frame > 1500 then
            peak.cpu = math.max(peak.cpu, s.cpu)
            peak.enemies = math.max(peak.enemies, s.enemies)
        end
        if frame % 60 == 0 then
            -- speed: game steps per screen refresh since the last line; 100% is full speed.
            local speed = math.floor((s.frame - last_step) * 100 / 60 + 0.5)
            last_step = s.frame
            print(string.format(
                'f=%5d cpu=%3d%% gpu=%3d%% upd=%3d grid=%3d draw=%3d enemies=%3d particles=%3d lines=%4d index=%2d dropped=%4d score=%7d lives=%d mode=%d wpn=%d bul=%3d fps=%d speed=%3d%%%s',
                frame, pct(s.cpu), pct(s.gpu), pct(s.update), pct(s.grid),
                pct(s.draw), s.enemies, s.particles, s.lines, s.index, s.dropped, s.score, s.lives, s.mode, s.weapon + 1, s.bullets, 60 / math.max(1, s.ticks), speed, sound_stats()))
        end
    end

    if prof_out and frame == 1600 then
        PCSX.Profiler.stop()
        PCSX.Profiler.clear()
        PCSX.Profiler.start()
    end
    -- 20 frames after the score first goes up: the kill's point popup.
    if s and s.score > 0 and not popup_shot_at then popup_shot_at = frame + 20 end
    if popup_shot_at == frame then save('00_popup') end
    if shots[frame] then save(shots[frame]) end
    if frame >= QUIT then
        print(string.format('peak (stress phase): cpu=%d%% enemies=%d', pct(peak.cpu), peak.enemies))
        if prof_out then
            PCSX.Profiler.stop()
            PCSX.Profiler.saveCallgrind(prof_out)
        end
        PCSX.quit(0)
    end
end)
