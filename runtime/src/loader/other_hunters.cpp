// Other hunters (Settings → Graphics → Other hunters): in multiplayer, the other players' effects, or the other
// players themselves, left out of the picture to spare the GPU, like Frontier's simple team display. Only what's drawn
// changes: their hunters still play, hit and send what they do as before, and their names and map icons stay.
//
// Each other hunter is a GameObject (PlayerManager.getPlayer) with its weapon, armour and effects in GameObjects
// below it. Once a second the tree is walked again; every frame, "No effects" switches off the via.effect.EffectPlayer
// components found there, and "Simple" also stops each GameObject in it from drawing (DrawSelf) and puts a cone in the
// player's colour where the hunter stands, as Frontier does: a ball over a point down to the feet, drawn on the MOD
// UI's overlay (always there in the Lua builds, menu open or not). Whatever was switched off is switched back on when
// the option goes back to Full or the hunter leaves.

#include "loader/other_hunters.h"

#include <cstdio>

#include <lua.hpp>

#include "nnsdk/ini.h"

namespace mod_lua {
namespace {

constexpr char kScript[] = R"lua(
local read_mode = ...

local mode = 0        -- 0 full, 1 no effects, 2 simple
-- By slot: {key = the GameObject's address, objects = GameObjects in its tree, effects = its EffectPlayers,
-- changed = {address = {obj, kind}} what this script switched off, to switch back on}
local hunters = {}
local logged = {}
local frame = 0

local function call(obj, method, ...)
    local args = {...}
    local ok, v = pcall(function() return obj:call(method, table.unpack(args)) end)
    if ok then return v end
    return nil
end

local function type_name(obj)
    local ok, v = pcall(function() return obj:get_type_definition():get_full_name() end)
    return ok and v or nil
end

-- The GameObject and every one below it (by their transforms), at most 512
local function walk(go, objects, effects)
    local stack, guard = {go}, 0
    while #stack > 0 and guard < 512 do
        local g = table.remove(stack)
        guard = guard + 1
        objects[#objects + 1] = g
        local comps = call(g, "get_Components")
        local ok, list = pcall(function() return comps:get_elements() end)
        for _, c in ipairs(ok and list or {}) do
            if type_name(c) == "via.effect.EffectPlayer" then effects[#effects + 1] = c end
        end
        local t = call(g, "get_Transform")
        local child = t and call(t, "get_Child")
        local n = 0
        while child and n < 128 do
            local cg = call(child, "get_GameObject")
            if cg then stack[#stack + 1] = cg end
            child = call(child, "get_Next")
            n = n + 1
        end
    end
end

local function others()
    local pm = sdk.get_managed_singleton("snow.player.PlayerManager")
    if not pm then return {} end
    local master = call(pm, "getMasterPlayerID")
    local list = {}
    for slot = 0, 3 do
        if slot ~= master then
            local p = call(pm, "getPlayer", slot)
            local go = p and call(p, "get_GameObject")
            if go then list[slot] = go end
        end
    end
    return list
end

local function switch_off(h, obj, kind)
    local key = call(obj, "get_address")
    if not key then return end
    local ok
    if kind == "draw" then
        if call(obj, "get_DrawSelf") == false then return end
        ok = pcall(function() obj:call("set_DrawSelf", false) end)
    else
        if call(obj, "get_Enabled") == false then return end
        ok = pcall(function() obj:call("set_Enabled", false) end)
    end
    if ok and not h.changed[key] then h.changed[key] = {obj, kind} end
end

local function restore(h)
    for key, e in pairs(h.changed) do
        if e[2] == "draw" then
            pcall(function() e[1]:call("set_DrawSelf", true) end)
        else
            pcall(function() e[1]:call("set_Enabled", true) end)
        end
        h.changed[key] = nil
    end
end

local function refresh()
    local found = others()
    local seen = {}
    for slot, go in pairs(found) do
        local key = call(go, "get_address")
        local h = hunters[slot]
        if not h or h.key ~= key then
            h = {key = key, changed = {}}  -- (another hunter in the slot: the old one's objects went with it)
            hunters[slot] = h
        end
        h.go = go
        h.objects, h.effects = {}, {}
        walk(go, h.objects, h.effects)
        seen[slot] = true
        local tag = slot .. ":" .. tostring(key) .. ":" .. mode
        if not logged[tag] then
            logged[tag] = true
            log.info(string.format("[hunters] slot %d: %d objects, %d effect players (%s)", slot, #h.objects,
                #h.effects, mode == 2 and "simple" or "no effects"))
        end
    end
    for slot in pairs(hunters) do
        if not seen[slot] then hunters[slot] = nil end  -- (left: its objects went with it)
    end
end

re.on_pre_application_entry("BeginRendering", function()
    frame = frame + 1
    if frame % 30 == 1 then
        local ok, m = pcall(read_mode)
        if ok and m and m ~= mode then
            for _, h in pairs(hunters) do restore(h) end
            hunters = {}
            mode = m
        end
    end
    if mode == 0 then return end
    if frame % 60 == 1 then pcall(refresh) end
    for _, h in pairs(hunters) do
        for _, e in ipairs(h.effects) do switch_off(h, e, "effect") end
        if mode == 2 then
            for _, g in ipairs(h.objects) do switch_off(h, g, "draw") end
        end
        if not h.reported then
            h.reported = true
            local n = 0
            for _ in pairs(h.changed) do n = n + 1 end
            log.info(string.format("[hunters] %d switched off", n))
        end
    end
end)

-- The players' colours, as the game's own markers for 1P to 4P (red, blue, yellow, green); ImGui's 0xAABBGGRR
local COLOURS = {[0] = 0xF03838E8, 0xF0F08A30, 0xF028D2F0, 0xF050D048}
local HEIGHT = 1.7  -- metres from the feet to the top of the cone

local function screen(x, y, z)
    local ok, v = pcall(draw.world_to_screen, Vector3f.new(x, y, z))
    if not ok or not v then return nil end
    return v.x, v.y
end

re.on_frame(function()
    if mode ~= 2 then return end
    for slot, h in pairs(hunters) do
        local t = h.go and call(h.go, "get_Transform")
        local p = t and call(t, "get_Position")
        if p then
            local fx, fy = screen(p.x, p.y, p.z)
            local tx, ty = screen(p.x, p.y + HEIGHT, p.z)
            if fx and tx and fy > ty then
                local size = fy - ty
                local r = size * 0.13
                local colour = COLOURS[slot] or 0xF0FFFFFF
                pcall(draw.filled_circle, tx, ty + r, r, colour, 24)
                local top = ty + r * 2.15
                pcall(draw.filled_quad, tx - r * 1.05, top, tx + r * 1.05, top, fx, fy, fx, fy, colour)
            end
        end
    end
end)
)lua";

long long g_stamp = -1;
int g_mode = 0;

// read_mode(): 0 full, 1 no effects, 2 simple (mhr.ini other_hunters_no_effects / other_hunters_hidden)
int read_mode(lua_State *L) {
    const long long stamp = nnsdk::ini::stamp();
    if (stamp != g_stamp) {
        g_stamp = stamp;
        const nnsdk::ini::Values values = nnsdk::ini::read();
        g_mode = nnsdk::ini::on(values, "other_hunters_hidden", false)       ? 2
                 : nnsdk::ini::on(values, "other_hunters_no_effects", false) ? 1
                                                                             : 0;
    }
    lua_pushinteger(L, g_mode);
    return 1;
}

}  // namespace

void add_other_hunters(lua_State *L) {
    g_stamp = -1;
    const int top = lua_gettop(L);
    if (luaL_loadbufferx(L, kScript, sizeof kScript - 1, "=other_hunters", "t") != LUA_OK) {
        fprintf(stderr, "[hunters] %s\n", lua_tostring(L, -1));
    } else {
        lua_pushcfunction(L, read_mode);
        if (lua_pcall(L, 1, 0, 0) != LUA_OK) fprintf(stderr, "[hunters] %s\n", lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

}  // namespace mod_lua
