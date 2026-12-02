// Other hunters (Settings → Graphics → Other hunters): in multiplayer, the other players' effects, or the other
// players themselves, left out of the picture to spare the GPU, like Frontier's simple team display. Only what's drawn
// changes: their hunters still play, hit and send what they do as before, and their names and map icons stay.
//
// Each other hunter is a GameObject (PlayerManager.getPlayer) with its weapon, armour and effects in GameObjects
// below it; their buddies are networked objects (via.puppet.RemoteGameObject) of the owner's slot with a Palico or
// Palamute component. Once a second they're found and their trees walked again; every frame, "No effects" switches off
// the via.effect.EffectPlayer components found there, and "Simple" also stops each GameObject in them from drawing
// (DrawSelf) and puts a marker in the player's colour where each one stands, drawn on the MOD UI's overlay (always
// there in the Lua builds, menu open or not): for a hunter a head and shoulders over a point down to the feet with the
// player's name in yellow above it (as the game writes it), for a Palico a cat's head with pointed ears, for a
// Palamute a dog's with hanging ears (no names, as in the game). Whatever was switched off is switched back on when
// the option goes back to Full or it leaves.

#include "loader/other_hunters.h"

#include <cstdio>

#include <lua.hpp>

#include "nnsdk/ini.h"

namespace mod_lua {
namespace {

constexpr char kScript[] = R"lua(
local read_mode = ...

local mode = 0        -- 0 full, 1 no effects, 2 simple
-- The other players' hunters and buddies, by "p<slot>" or "b<address>": {key = the GameObject's address, go,
-- kind = "hunter", "cat" or "dog", owner = the player's slot, objects = GameObjects in its tree, effects = its
-- EffectPlayers, changed = {address = {obj, kind}} what this script switched off, to switch back on}
local entries = {}
local names = {}      -- by slot: the player's name
local logged = {}
local frame = 0

local function call(obj, method, ...)
    local args = {...}
    local ok, v = pcall(function() return obj:call(method, table.unpack(args)) end)
    if ok then return v end
    return nil
end

local function field(obj, name)
    local ok, v = pcall(function() return obj:get_field(name) end)
    if ok then return v end
    return nil
end

local function type_name(obj)
    local ok, v = pcall(function() return obj:get_type_definition():get_full_name() end)
    return ok and v or nil
end

local function components(go)
    local comps = call(go, "get_Components")
    local ok, list = pcall(function() return comps:get_elements() end)
    return ok and list or {}
end

-- The GameObject and every one below it (by their transforms), at most 512
local function walk(go, objects, effects)
    local stack, guard = {go}, 0
    while #stack > 0 and guard < 512 do
        local g = table.remove(stack)
        guard = guard + 1
        objects[#objects + 1] = g
        for _, c in ipairs(components(g)) do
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

-- {id = {go, kind, owner}} for everything of the other players that's in the scene
local function others()
    local list = {}
    local pm = sdk.get_managed_singleton("snow.player.PlayerManager")
    local master = pm and call(pm, "getMasterPlayerID")
    if master == nil then return list end
    for slot = 0, 3 do
        if slot ~= master then
            local p = call(pm, "getPlayer", slot)
            local go = p and call(p, "get_GameObject")
            if go then list["p" .. slot] = {go, "hunter", slot} end
        end
    end
    -- Buddies: the networked objects (via.puppet.RemoteGameObject, the owner's slot in MasterIndex) that are a
    -- Palico (snow.otomo.Otomo...Airou) or a Palamute (...Dog) of someone else
    local sm = sdk.get_native_singleton("via.SceneManager")
    local smt = sdk.find_type_definition("via.SceneManager")
    local scene = sm and smt and sdk.call_native_func(sm, smt, "get_CurrentScene")
    local rgos = scene and scene:call("findComponents(System.Type)", sdk.typeof("via.puppet.RemoteGameObject"))
    local ok, elements = pcall(function() return rgos:get_elements() end)
    for _, rgo in ipairs(ok and elements or {}) do
        local owner = call(rgo, "get_MasterIndex")
        local go = call(rgo, "get_GameObject")
        if go and type(owner) == "number" and owner >= 0 and owner <= 3 and owner ~= master
            and call(rgo, "get_IsMaster") ~= true then
            for _, c in ipairs(components(go)) do
                local n = type_name(c) or ""
                if n:find("^snow%.otomo%.Otomo") and (n:find("Airou$") or n:find("Dog$")) then
                    local key = call(go, "get_address")
                    if key then list["b" .. tostring(key)] = {go, n:find("Dog$") and "dog" or "cat", owner} end
                    break
                end
            end
        end
    end
    return list
end

-- A LobbyManager list of names by slot: the first of the fields that has any ({field, name field, slot field})
local function names_from(lm, sources)
    local found = {}
    for _, src in ipairs(sources) do
        local list = field(lm, src[1])
        local count = list and call(list, "get_Count") or 0
        for i = 0, count - 1 do
            local info = call(list, "get_Item", i)
            local name = info and field(info, src[2])
            local index = info and field(info, src[3])
            if type(name) == "string" and name ~= "" and type(index) == "number" and not found[index] then
                found[index] = name
            end
        end
        if next(found) then break end
    end
    return found
end

-- The players' names by slot (_questHunterInfo in a quest, _hunterInfo in the hub)
local function read_names()
    local lm = sdk.get_managed_singleton("snow.LobbyManager")
    if not lm then return end
    names = names_from(lm, {{"_questHunterInfo", "_name", "_memberIndex"}, {"_hunterInfo", "_name", "_memberIndex"}})
end

local function switch_off(e, obj, kind)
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
    if ok and not e.changed[key] then e.changed[key] = {obj, kind} end
end

local function restore(e)
    for key, c in pairs(e.changed) do
        if c[2] == "draw" then
            pcall(function() c[1]:call("set_DrawSelf", true) end)
        else
            pcall(function() c[1]:call("set_Enabled", true) end)
        end
        e.changed[key] = nil
    end
end

local function refresh()
    local found = others()
    for id, f in pairs(found) do
        local go, kind, owner = f[1], f[2], f[3]
        local key = call(go, "get_address")
        local e = entries[id]
        if not e or e.key ~= key then
            e = {key = key, changed = {}}  -- (another one in the slot: the old one's objects went with it)
            entries[id] = e
        end
        e.go, e.kind, e.owner = go, kind, owner
        e.objects, e.effects = {}, {}
        walk(go, e.objects, e.effects)
        local tag = id .. ":" .. tostring(key) .. ":" .. mode
        if not logged[tag] then
            logged[tag] = true
            log.info(string.format("[hunters] %s of player %d: %d objects, %d effect players (%s)", kind, owner,
                #e.objects, #e.effects, mode == 2 and "simple" or "no effects"))
        end
    end
    for id in pairs(entries) do
        if not found[id] then entries[id] = nil end  -- (gone: its objects went with it)
    end
    if mode == 2 then read_names() end
end

re.on_pre_application_entry("BeginRendering", function()
    frame = frame + 1
    if frame % 30 == 1 then
        local ok, m = pcall(read_mode)
        if ok and m and m ~= mode then
            for _, e in pairs(entries) do restore(e) end
            entries = {}
            mode = m
        end
    end
    if mode == 0 then return end
    if frame % 60 == 1 then pcall(refresh) end
    for _, e in pairs(entries) do
        for _, c in ipairs(e.effects) do switch_off(e, c, "effect") end
        if mode == 2 then
            for _, g in ipairs(e.objects) do switch_off(e, g, "draw") end
        end
        if not e.reported then
            e.reported = true
            local n = 0
            for _ in pairs(e.changed) do n = n + 1 end
            log.info(string.format("[hunters] %s of player %d: %d switched off", e.kind, e.owner, n))
        end
    end
end)

-- The players' colours, as the game's own markers for 1P to 4P (red, blue, yellow, green); ImGui's 0xAABBGGRR
local COLOURS = {[0] = 0xF03838E8, 0xF0F08A30, 0xF028D2F0, 0xF050D048}
local OUTLINE = 0xC0101010
local HEIGHT = {hunter = 1.7, cat = 1.0, dog = 1.4}  -- metres from the feet to the top of the marker

local function darker(colour)
    local r, g, b = colour & 0xFF, (colour >> 8) & 0xFF, (colour >> 16) & 0xFF
    return (colour & 0xFF000000) | ((b * 3 // 5) << 16) | ((g * 3 // 5) << 8) | (r * 3 // 5)
end

local function screen(x, y, z)
    local ok, v = pcall(draw.world_to_screen, Vector3f.new(x, y, z))
    if not ok or not v then return nil end
    return v.x, v.y
end

local function circle(x, y, r, colour) pcall(draw.filled_circle, x, y, r, colour, 24) end
local function tri(ax, ay, bx, by, cx, cy, colour) pcall(draw.filled_quad, ax, ay, bx, by, cx, cy, cx, cy, colour) end
local function quad(ax, ay, bx, by, cx, cy, dx, dy, colour)
    pcall(draw.filled_quad, ax, ay, bx, by, cx, cy, dx, dy, colour)
end

-- A hunter: a round head over a pair of shoulders, like the buddies' heads
local function hunter(x, y, r, colour)
    local o = math.max(1.5, r * 0.12)
    quad(x - 0.62 * r - o, y + 0.95 * r - o, x + 0.62 * r + o, y + 0.95 * r - o, x + 1.3 * r + o, y + 2.25 * r + o,
         x - 1.3 * r - o, y + 2.25 * r + o, OUTLINE)
    circle(x, y, r + o, OUTLINE)
    quad(x - 0.62 * r, y + 0.95 * r, x + 0.62 * r, y + 0.95 * r, x + 1.3 * r, y + 2.25 * r, x - 1.3 * r, y + 2.25 * r,
         colour)
    circle(x, y, r, colour)
    circle(x - 0.38 * r, y - 0.05 * r, r * 0.14, OUTLINE)
    circle(x + 0.38 * r, y - 0.05 * r, r * 0.14, OUTLINE)
end

-- A Palico: a round head with two pointed ears and two eyes
local function cat(x, y, r, colour)
    local o = math.max(1.5, r * 0.12)
    for _, s in ipairs({-1, 1}) do
        tri(x + s * 0.98 * r, y - 0.2 * r, x + s * 0.15 * r, y - 0.95 * r, x + s * 0.92 * r, y - 1.45 * r, OUTLINE)
    end
    circle(x, y, r + o, OUTLINE)
    for _, s in ipairs({-1, 1}) do
        tri(x + s * 0.85 * r, y - 0.3 * r, x + s * 0.25 * r, y - 0.85 * r, x + s * 0.82 * r, y - 1.25 * r, colour)
    end
    circle(x, y, r, colour)
    circle(x - 0.38 * r, y - 0.05 * r, r * 0.14, OUTLINE)
    circle(x + 0.38 * r, y - 0.05 * r, r * 0.14, OUTLINE)
end

-- A Palamute: a round head with two long ears hanging at the sides and a nose
local function dog(x, y, r, colour)
    local o = math.max(1.5, r * 0.12)
    circle(x, y, r + o, OUTLINE)
    circle(x, y, r, colour)
    local ear = darker(colour)
    for _, s in ipairs({-1, 1}) do
        quad(x + s * 0.45 * r, y - 1.0 * r - o, x + s * 1.05 * r + s * o, y - 0.65 * r,
             x + s * 1.3 * r + s * o, y + 0.75 * r + o, x + s * 0.75 * r, y + 0.85 * r + o, OUTLINE)
        quad(x + s * 0.5 * r, y - 0.9 * r, x + s * 1.0 * r, y - 0.6 * r, x + s * 1.2 * r, y + 0.7 * r,
             x + s * 0.8 * r, y + 0.75 * r, ear)
    end
    circle(x - 0.3 * r, y - 0.2 * r, r * 0.12, OUTLINE)
    circle(x + 0.3 * r, y - 0.2 * r, r * 0.12, OUTLINE)
    circle(x, y + 0.32 * r, r * 0.16, OUTLINE)
end

-- The text centred over x, its bottom at y, in the yellow the game writes other hunters' names in, with a shadow
local function label(text, x, y)
    local ok, v = pcall(imgui.calc_text_size, text)
    local w, h = ok and v and v.x or #text * 8, ok and v and v.y or 16
    pcall(draw.text, text, x - w / 2 + 1, y - h + 1, 0xC0000000)
    pcall(draw.text, text, x - w / 2, y - h, 0xFF5CD8F0)
end

re.on_frame(function()
    if mode ~= 2 then return end
    for _, e in pairs(entries) do
        local t = e.go and call(e.go, "get_Transform")
        local p = t and call(t, "get_Position")
        if p then
            local fx, fy = screen(p.x, p.y, p.z)
            local tx, ty = screen(p.x, p.y + HEIGHT[e.kind], p.z)
            if fx and tx and fy > ty then
                local size = fy - ty
                local colour = COLOURS[e.owner] or 0xF0FFFFFF
                if e.kind == "hunter" then
                    -- (the head and shoulders over a small point down to the feet, the name above)
                    local r = size * 0.16
                    local cy = ty + r
                    hunter(tx, cy, r, colour)
                    local top = cy + r * 2.25
                    tri(fx - r * 0.45, top, fx + r * 0.45, top, fx, fy, colour)
                    local name = names[e.owner]
                    if name then label(name, tx, ty - 4) end
                else
                    -- (the head floating over a small point down to the feet)
                    local r = size * 0.22
                    local cy = ty + r
                    if e.kind == "cat" then cat(tx, cy, r, colour) else dog(tx, cy, r, colour) end
                    tri(fx - r * 0.35, cy + r * 1.25, fx + r * 0.35, cy + r * 1.25, fx, fy, colour)
                end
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
