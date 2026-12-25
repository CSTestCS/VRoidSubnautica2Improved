"""Runs Scripts/thirdperson.lua against a fake game. Needs: pip install lupa"""
import os, tempfile, lupa
here = os.path.dirname(os.path.abspath(__file__))
scripts = os.path.join(here, "../mod/Subnautica2/Binaries/Win64/ue4ss/Mods/VRoidAvatar/Scripts")
os.chdir(tempfile.mkdtemp())
lua = lupa.LuaRuntime(unpack_returned_tuples=True)
lua.globals().source = open(os.path.join(scripts, "thirdperson.lua")).read()
lua.execute(r'''
log, keys, head, ids, fail = {}, {}, nil, 0, nil
print = function(s) log[#log + 1] = s end
-- Reading or writing anything the fake does not define is an error, so a misspelt engine name fails the test.
function new(t, fields)
    ids = ids + 1
    local id, alive = ids, true
    fields.IsValid = function() return alive end
    fields.GetAddress = function() return id end
    fields.kill = function() alive = false end
    return setmetatable(t, { __index = function(_, k) assert(alive or k == "IsValid" or k == "GetAddress", "used a dead object: " .. k)
        if fields[k] == nil then error("no such member " .. k) end return fields[k] end,
        __newindex = function(_, k, v) if fields[k] == nil then error("no such member " .. k) end fields[k] = v end })
end
arms, cameras = {}, {}
world = new({}, { SpawnActor = function(_, class, at, rot) assert(class == cameraClass and at.X == 1)
    local c = new({}, { CameraComponent = new({}, { bConstrainAspectRatio = true, fov = 0, SetFieldOfView = function(s, f) s.fov = f end }),
        parent = false, K2_AttachToComponent = function(s, arm, socket) assert(socket == "SpringEndpoint"); s.parent = arm end,
        K2_GetActorLocation = function() return { X = 1, Y = 2, Z = 253 } end, K2_DestroyActor = function(s) s.kill() end })
    cameras[#cameras + 1] = c; return c end })
function newPawn(name) return new({}, { GetFullName = function() return name end, GetWorld = function() return world end,
    K2_GetActorLocation = function() return { X = 1, Y = 2, Z = 3 } end,
    AddComponentByClass = function(_, class, manual, transform, deferred) assert(class == armClass and transform.Rotation.W == 1)
        if fail then error("engine trouble") end
        local a = new({}, { TargetArmLength = 0, TargetOffset = {}, SocketOffset = {}, bUsePawnControlRotation = false, bDoCollisionTest = false,
            K2_DestroyComponent = function(s, owner) assert(owner:IsValid()); s.kill() end })
        arms[#arms + 1] = a; return a end }) end
armClass, cameraClass = new({}, {}), new({}, {})
pawn = newPawn("BP_Character_01_C /Game/x")
pc = new({}, { Pawn = pawn, view = pawn, GetViewTarget = function(s) return s.view end,
    PlayerCameraManager = new({}, { GetFOVAngle = function() return 95 end,
        GetCameraLocation = function() return { X = 1, Y = 2, Z = 253 } end }),
    SetViewTargetWithBlend = function(s, t, a, b, c, d) assert(d == false); s.view = t end })
game = new({}, {})
statics = new({}, { GetPlayerController = function(_, g, i) assert(g == game and i == 0); return pc end })
FindFirstOf = function() return game end
FName = function(s) return s end
StaticFindObject = function(p) return ({ ["/Script/Engine.Default__GameplayStatics"] = statics,
    ["/Script/Engine.SpringArmComponent"] = armClass, ["/Script/Engine.CameraActor"] = cameraClass })[p] end
Key = { F9 = "F9", PAGE_UP = "UP", PAGE_DOWN = "DOWN", F7 = "F7" }
RegisterKeyBind = function(k, f) keys[k] = f end
LoopInGameThreadWithDelay = function(_, f) step = f end
package.loadlib = function(_, n) return function() head = n end end
mod = load(source, "thirdperson.lua")()
mod.start(".")
local function on() return pc.view == cameras[#cameras] and cameras[#cameras] ~= nil and pc.view:IsValid() end

step(); assert(pc.view == pawn and head == "view_first" and #arms == 0)
keys.F9(); step()
local a = arms[1]
assert(on() and head == "view_third" and cameras[1].parent == a and a.bUsePawnControlRotation and a.bDoCollisionTest)
assert(a.TargetArmLength == 250 and a.TargetOffset.Z == 60 and a.SocketOffset.Y == 40)
assert(cameras[1].CameraComponent.fov == 95 and cameras[1].CameraComponent.bConstrainAspectRatio == false)
keys.UP(); keys.UP(); step(); assert(a.TargetArmLength == 200)
for _ = 1, 99 do keys.DOWN() end step(); assert(a.TargetArmLength == 1000)
for _ = 1, 99 do keys.UP() end step(); assert(a.TargetArmLength == 50)
keys.F9(); step(); assert(pc.view == pawn and head == "view_first" and not a:IsValid() and not cameras[1]:IsValid())
keys.F9(); step(); assert(on() and arms[2].TargetArmLength == 50)          -- the chosen distance is remembered
local cutscene = new({}, { GetFullName = function() return "Cutscene_C x" end })
pc.view = cutscene; step(); step(); assert(pc.view == cutscene and head == "view_first" and log[#log]:find("showing Cutscene_C"))
pc.view = pawn; step(); assert(on() and head == "view_third" and #arms == 2)     -- and taken back afterwards
local old = pawn; pawn = newPawn("BP_Character_01_C 2"); pc.Pawn = pawn; pc.view = pawn; old.kill()
step(); step(); assert(on() and #arms == 3)                                      -- respawn
local vehicle = newPawn("BP_Tadpole_C /Game/Character/x"); pc.Pawn = vehicle; pc.view = vehicle
step(); assert(log[#log]:find("controlling BP_Tadpole_C") and pc.view == vehicle and head == "view_first" and not arms[3]:IsValid())
pc.Pawn = pawn; pc.view = pawn; step(); assert(on())
local realPc = pc; pc = nil; step(); pc = realPc; step(); step(); assert(on())      -- loading screen
pc.view = pc; step(); assert(on())
keys.F9(); step(); fail = true; keys.F9(); step(); step()
assert(pc.view == pawn and head == "view_first" and log[#log]:find("engine trouble"))
fail = nil; keys.F9(); step(); assert(on())                                      -- can be tried again

for _ = 1, 25 do step() end
assert(log[#log]:find("picture is 0 cm from the camera, the camera 250 cm"))
-- The game's normal view may be something other than the character: the key takes it, and gives the same one back.
keys.F9(); step(); local own = new({}, { GetFullName = function() return "OwnView_C x" end }); pc.view = own
keys.F9(); step(); assert(on()); pc.view = own; step(); assert(on())
keys.F9(); step(); assert(pc.view == own and log[#log]:find("off"))

local s = mod.parse("distance = 9999 ; far\r\nside=-20\nheight=x\ntoggle_key = f7\nnonsense = 1\n")
assert(s.distance == 1000 and s.side == -20 and s.height == 60 and s.toggle_key == "F7" and log[#log]:find("nonsense"))
''')
made = [f for f in os.listdir(".") if f.endswith("camera.ini")]
assert made, "camera.ini was not created"
print("third person: all passed")
