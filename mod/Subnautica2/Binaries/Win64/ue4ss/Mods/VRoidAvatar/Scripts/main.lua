-- VRoid Avatar for Subnautica 2. All the work happens in VRoidAvatar.dll; this only calls it once per frame.
local here = (debug.getinfo(1, "S").source or ""):gsub("^@", ""):match("^(.*)[/\\][Ss]cripts[/\\][^/\\]*$")
local tick, why, folder
for _, dir in ipairs({ here or "", "ue4ss\\Mods\\VRoidAvatar", "Mods\\VRoidAvatar" }) do
    if dir ~= "" and not tick then
        local f, err = package.loadlib((dir:gsub("/", "\\")) .. "\\VRoidAvatar.dll", "vroid_tick")
        tick, why = f, why or err
        if f then folder = dir:gsub("/", "\\") end
    end
end
if not tick then
    print("[VRoidAvatar] Could not load VRoidAvatar.dll: " .. tostring(why) .. "\n")
    return
end
-- Per-material wetness settings (wetness.ini) and showing the avatar's head in third person. The avatar works without this, so a failure is only reported.
local wetness, wetnessWhy = package.loadlib(folder .. "\\VRoidWetness.dll", "wetness_init")
if wetness then
    wetness()
else
    print("[VRoidAvatar] Wetness settings are off: " .. tostring(wetnessWhy) .. "\n")
end
if EngineTickAvailable and LoopInGameThreadAfterFrames then
    LoopInGameThreadAfterFrames(1, function() tick() end)
else
    LoopInGameThreadWithDelay(8, function() tick() end)
end
-- Third-person camera (camera.ini).
local ok, problem = pcall(function() require("thirdperson").start(folder) end)
if not ok then
    print("[VRoidAvatar] Third person is off: " .. tostring(problem) .. "\n")
end
print("[VRoidAvatar] Loaded. Press F8 in game to choose an avatar.\n")
