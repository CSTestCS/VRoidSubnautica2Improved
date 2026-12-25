-- Third-person camera. It uses only standard Unreal parts: a spring arm on the player, which follows the look direction
-- and shortens when something is in the way, with a camera on its end that becomes the view. The game's own camera is
-- left alone, so switching back is just making the player the view again.
local M = {}

local DEFAULT_FILE = [[
; Third-person camera of the VRoid Avatar mod.
; Changes here apply the next time you switch third person on. Changed keys need a game restart.
; Key names are listed at the bottom of ue4ss\Mods\Keybinds\Scripts\main.lua

toggle_key   = F9
closer_key   = PAGE_UP
farther_key  = PAGE_DOWN

; Distances are in centimetres.
; distance: how far behind the character (50 to 1000)
distance     = 250
; height: above the middle of the character
height       = 60
; side: to the right, or to the left if negative
side         = 40
; field_of_view: in degrees, 0 = same as the game's
field_of_view = 0
; start_in_third_person: 1 = on as soon as you load into the world
start_in_third_person = 0
]]
local NUMBERS = {  -- default, lowest, highest
    distance = { 250, 50, 1000 },
    height = { 60, -200, 300 },
    side = { 40, -300, 300 },
    field_of_view = { 0, 0, 150 },
    start_in_third_person = { 0, 0, 1 },
}
local KEYS = { toggle_key = "F9", closer_key = "PAGE_UP", farther_key = "PAGE_DOWN" }
local ZOOM_STEP = 25

local folder, fileText
local settings = {}
local setView = {}  -- tells the avatar mod whether to show the head
local wanted, zoomSteps = false, 0
local rig  -- { pawn, arm, camera, shown } while third person is set up

local function say(text) print("[VRoidAvatar] " .. text .. "\n") end

local function valid(object)
    if not object then return false end
    local ok, result = pcall(function() return object:IsValid() end)
    return ok and result
end

local function same(a, b) return valid(a) and valid(b) and a:GetAddress() == b:GetAddress() end

local function clamp(value, low, high) return math.max(low, math.min(high, value)) end

function M.parse(text)
    local result = {}
    for name, limits in pairs(NUMBERS) do result[name] = limits[1] end
    for name, key in pairs(KEYS) do result[name] = key end
    for line in text:gmatch("[^\r\n]+") do
        local name, value = line:gsub("[;#].*", ""):match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
        if name and NUMBERS[name] and tonumber(value) then
            result[name] = clamp(tonumber(value), NUMBERS[name][2], NUMBERS[name][3])
        elseif name and KEYS[name] and value ~= "" then
            result[name] = value:upper()
        elseif name then
            say("camera.ini: cannot use '" .. name .. " = " .. value .. "'")
        end
    end
    return result
end

local function readSettings()
    local path = folder .. "\\camera.ini"
    local file = io.open(path, "r")
    local text
    if file then
        text = file:read("a")
        file:close()
    else
        text = DEFAULT_FILE
        file = io.open(path, "w")
        if file then
            file:write(text)
            file:close()
        end
    end
    if text ~= fileText then  -- otherwise keep the distance chosen with the keys
        fileText = text
        settings = M.parse(text)
    end
end

local function showHead(on)
    if rig.shown == on then return end
    rig.shown = on
    local tell = on and setView.third or setView.first
    if tell then tell() end
end

local function findPlayer()
    local statics = StaticFindObject("/Script/Engine.Default__GameplayStatics")
    local game = FindFirstOf("GameInstance")
    if not valid(statics) or not valid(game) then return end
    local controller = statics:GetPlayerController(game, 0)
    if not valid(controller) then return end
    local pawn = controller.Pawn
    if valid(pawn) and pawn:GetFullName():find("PlayerCharacter", 1, true) then return controller, pawn end
    return controller
end

local function remove(controller)
    if not rig then return end
    local old = rig
    showHead(false)
    rig = nil
    if valid(controller) and valid(old.pawn) and same(controller:GetViewTarget(), old.camera) then
        controller:SetViewTargetWithBlend(old.pawn, 0.0, 0, 0.0, false)
    end
    if valid(old.camera) then old.camera:K2_DestroyActor() end
    if valid(old.arm) and valid(old.pawn) then old.arm:K2_DestroyComponent(old.pawn) end
end

local function build(controller, pawn)
    local armClass = StaticFindObject("/Script/Engine.SpringArmComponent")
    local cameraClass = StaticFindObject("/Script/Engine.CameraActor")
    if not valid(armClass) or not valid(cameraClass) then error("this version of the game has no spring arm or camera") end

    rig = { pawn = pawn, shown = false }
    local arm = pawn:AddComponentByClass(armClass, false, {
        Rotation = { X = 0.0, Y = 0.0, Z = 0.0, W = 1.0 },
        Translation = { X = 0.0, Y = 0.0, Z = 0.0 },
        Scale3D = { X = 1.0, Y = 1.0, Z = 1.0 },
    }, false)
    if not valid(arm) then error("could not add the camera arm") end
    rig.arm = arm
    arm.TargetArmLength = settings.distance
    arm.TargetOffset = { X = 0.0, Y = 0.0, Z = settings.height }
    arm.SocketOffset = { X = 0.0, Y = settings.side, Z = 0.0 }
    arm.bUsePawnControlRotation = true
    arm.bDoCollisionTest = true

    local at = pawn:K2_GetActorLocation()
    local camera = pawn:GetWorld():SpawnActor(cameraClass, { X = at.X, Y = at.Y, Z = at.Z }, { Pitch = 0.0, Yaw = 0.0, Roll = 0.0 })
    if not valid(camera) then error("could not create the camera") end
    rig.camera = camera
    local lens = camera.CameraComponent
    lens.bConstrainAspectRatio = false  -- a camera actor adds black bars by default
    local fov = settings.field_of_view
    if fov < 5 then fov = controller.PlayerCameraManager:GetFOVAngle() end
    lens:SetFieldOfView(fov)
    camera:K2_AttachToComponent(arm, FName("SpringEndpoint"), 2, 2, 1, false)  -- snap position and rotation, keep scale
end

local function update()
    if not wanted and not rig then return end
    local controller, pawn = findPlayer()

    -- A new character (respawn, loading, entering a vehicle) needs a new rig.
    if rig and (not wanted or not same(rig.pawn, pawn) or not valid(rig.arm) or not valid(rig.camera)) then remove(controller) end
    if not wanted or not pawn then return end

    if zoomSteps ~= 0 then
        settings.distance = clamp(settings.distance + zoomSteps * ZOOM_STEP, NUMBERS.distance[2], NUMBERS.distance[3])
        zoomSteps = 0
        if rig then rig.arm.TargetArmLength = settings.distance end
    end

    -- Only ever take the view from the player, never from a cutscene, vehicle or other camera of the game.
    local view = controller:GetViewTarget()
    -- After loading, the view can be on nothing or on the controller itself; that is not another camera either.
    if not valid(view) or same(view, pawn) or same(view, controller) then
        if not rig then build(controller, pawn) end
        controller:SetViewTargetWithBlend(rig.camera, 0.0, 0, 0.0, false)
        showHead(true)
    elseif rig then
        showHead(same(view, rig.camera))
    end
end

function M.step()
    local ok, problem = pcall(update)
    if ok then return end
    say("third person stopped: " .. tostring(problem))
    wanted = false
    pcall(function() remove((findPlayer())) end)
end

function M.toggle()
    wanted = not wanted
    zoomSteps = 0
    if wanted then readSettings() end
end

function M.start(modFolder)
    folder = modFolder
    local dll = folder .. "\\VRoidWetness.dll"
    setView.third = package.loadlib(dll, "view_third")
    setView.first = package.loadlib(dll, "view_first")
    if setView.first then setView.first() end  -- mods may have been reloaded while in third person
    readSettings()
    wanted = settings.start_in_third_person == 1

    -- Key callbacks do not run on the game thread, so they only leave a note for update().
    local actions = {
        toggle_key = M.toggle,
        closer_key = function() if wanted then zoomSteps = zoomSteps - 1 end end,
        farther_key = function() if wanted then zoomSteps = zoomSteps + 1 end end,
    }
    for name, action in pairs(actions) do
        local key = Key[settings[name]]
        if not key then
            say("camera.ini: there is no key called " .. settings[name] .. ", using " .. KEYS[name])
            key = Key[KEYS[name]]
        end
        RegisterKeyBind(key, action)
    end
    LoopInGameThreadWithDelay(50, M.step)
    say("Press " .. settings.toggle_key .. " for third person.")
end

return M
