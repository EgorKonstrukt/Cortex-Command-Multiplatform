local factionid = "Untitled"
print("Loading " .. factionid)

CF_Factions[#CF_Factions + 1] = factionid
CF_FactionNames[factionid] = "Untitled"
CF_InfantryModules[factionid] = "untitled.rte"

CF_LightWeaponSets[factionid] = {
	"Laser Pistol",
	"9mm SMG",
	"Plasma Pistol",
	"Point Rifle",
	"Laser Rifle",
	"Tri-Beam Laser",
	"Laser SMG",
	"10mm SMG",
	"Sawed-off 12-Gauge",
	"Laser Capacitor",
	"Plasma Rifle",
	"Specialist SMG",
	"Enhanced Rifle",
}
CF_HeavyWeaponSets[factionid] = {
	"Victory Rifle",
	"Shattergun",
	"Tesla Rifle",
	"Flamethrower",
	"Gauss Rifle",
	"Gatling Laser",
	"Proto Launcher",
	"Anti-Craft Device",
	"Adv. Kalash",
	"Enforcer Rifle",
}
CF_ExplosiveSets[factionid] = { "Hybrid Grenade", "Plasma Grenade", "Acid Bomb" }
CF_ActorSets[factionid] = { "Heavy Merc", "Standard Merc" }
CF_Probabilities[factionid] = { 0.40, 0.30, 0.25, 0.15 }

CF_ArmorCrabs[factionid] = { "Laser Drone", "Plasma Drone" }
CF_ArmorHumans[factionid] = { "Patchbot Seeker", "Riot Merc", "Specialist Enforcer", "Specialist Suppressor" }

if CF_Dropships then
	CF_Dropships[factionid] = { "Armored Drop Ship" }
	CF_DropshipModules[factionid] = { "untitled.rte" }
end

print("Load complete " .. factionid)
