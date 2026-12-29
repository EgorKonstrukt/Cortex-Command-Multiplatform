-- Unique Faction ID
local factionid = "untitled"
print("Loading " .. factionid)

CF_Factions[#CF_Factions + 1] = factionid

-- Faction name
CF_FactionNames[factionid] = "Untitled"
-- Faction description
CF_FactionDescriptions[factionid] =
	"A large group of castaway scientists specialized in energy weapons.  Partially branching from the Ronin, their soldiers mostly consist of medium-armored mercenary clones.  Although they might appear to be lightly armed, their technology outpowers many factions' weaponry."
-- Set true if faction is selectable by player or AI
CF_FactionPlayable[factionid] = true

-- Modules needed for this faction
CF_RequiredModules[factionid] = { "Base.rte", "untitled.rte" }

-- Set faction nature
-- Available values ORGANIC, SYNTHETIC
CF_FactionNatures[factionid] = CF_FactionTypes.ORGANIC -- Although they have a humanoid robot, too

-- Define faction bonuses, in percents
-- Scan price reduction
CF_ScanBonuses[factionid] = 0
-- Relation points increase
CF_RelationsBonuses[factionid] = -20
-- Hew HQ build price reduction
CF_ExpansionBonuses[factionid] = 0

-- Gold per turn increase
CF_MineBonuses[factionid] = 0
-- Science per turn increase
CF_LabBonuses[factionid] = 20
-- Delivery time reduction
CF_AirfieldBonuses[factionid] = 0
-- Superweapon targeting reduction
CF_SuperWeaponBonuses[factionid] = 0
-- Unit price reduction
CF_FactoryBonuses[factionid] = 0
-- Body price reduction
CF_CloneBonuses[factionid] = 10
-- HP regeneration increase
CF_HospitalBonuses[factionid] = 0
-- Hack time decrease
CF_HackTimeBonuses[factionid] = 30
-- Hack reward increase
CF_HackRewardBonuses[factionid] = 60

-- Percentage of troops sent to brainhunt or attack player LZ when AI is defending (default - CF_DefaultBrainHuntRatio)
-- If this value is less then default then faction is marked as Defensive if it's more, then as Offensive
CF_BrainHuntRatios[factionid] = 65

-- Define brain unit
CF_Brains[factionid] = "Patchbot Brain"
CF_BrainModules[factionid] = "untitled.rte"
CF_BrainClasses[factionid] = "AHuman"
CF_BrainPrices[factionid] = 600

-- Define dropship
CF_Crafts[factionid] = "Armored Drop Ship"
CF_CraftModules[factionid] = "untitled.rte"
CF_CraftClasses[factionid] = "ACDropShip"
CF_CraftPrices[factionid] = 400

-- Define superweapon script
CF_SuperWeaponScripts[factionid] = "UnmappedLands2.rte/SuperWeapons/Bombing.lua"

-- Define prefered presets to choose from when deploying troops in tactical mode
CF_PreferedTacticalPresets[factionid] = {
	CF_PresetTypes.INFANTRY1,
	CF_PresetTypes.INFANTRY1,
	CF_PresetTypes.INFANTRY2,
	CF_PresetTypes.INFANTRY2,
	CF_PresetTypes.SNIPER,
	CF_PresetTypes.SHOTGUN,
	CF_PresetTypes.HEAVY1,
	CF_PresetTypes.HEAVY1,
	CF_PresetTypes.HEAVY2,
	CF_PresetTypes.HEAVY2,
	CF_PresetTypes.ARMOR1,
	CF_PresetTypes.ARMOR2,
	CF_PresetTypes.ENGINEER,
}

-- Define default tactical AI model
-- Ronin are unpreidctable, so are Untitled
-- Although Squad and Console Hunters would work too, I'll go with Random
CF_FactionAIModels[factionid] = "RANDOM"

-- Define research queue. This queue controls how AI will research available tech
-- Weapon, item and actor ID's:
-- PS - pistol
-- RF - rifle
-- SH - shotgun
-- SN - sniper
-- HV - heavy
-- SD - shield
-- DG - digger
-- GR - grenade
-- LA - light actor
-- HA - heavy actor
-- AA - armoured actor
-- TA - turret actor
-- Syntax is simple, for example:
-- PS1-RF2+ = try to research any pistol with power level 1 if it's not available then try to research
-- any rifle with power level 2 or higher. When ai finishes queue it starts from the begining. You can
-- leave queue unspecified in this case UL2 will use it's default queue.
CF_ResearchQueues[factionid] = "PS1+SH1+GR1+SH2+SD1+HA1+DG1+SN1+HV1+RF1+AA1+TA1+LA1+"

-- Define buyable actors available for purchase or unlocks
CF_ActNames[factionid] = {}
CF_ActPresets[factionid] = {}
CF_ActModules[factionid] = {}
CF_ActPrices[factionid] = {}
CF_ActDescriptions[factionid] = {}
CF_ActUnlockData[factionid] = {}
CF_ActClasses[factionid] = {}
CF_ActTypes[factionid] = {} -- AI will select different weapons based on this value
CF_ActPowers[factionid] = {} -- AI will select weapons based on this value 1 - weakest, 10 toughest, 0 never use
CF_ActOffsets[factionid] = {}

-- Available actor types
-- LIGHT, HEAVY, ARMOR, TURRET

local i = 0
i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Standard Merc"
CF_ActPresets[factionid][i] = "Standard Merc"
CF_ActModules[factionid][i] = "untitled.rte"
CF_ActPrices[factionid][i] = 100
CF_ActDescriptions[factionid][i] = "Medium-armored mercenary specialized in energy weapons."
CF_ActUnlockData[factionid][i] = 0 -- 0 means available at start
CF_ActTypes[factionid][i] = CF_ActorTypes.LIGHT
CF_ActPowers[factionid][i] = 4

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Heavy Merc"
CF_ActPresets[factionid][i] = "Heavy Merc"
CF_ActModules[factionid][i] = "untitled.rte"
CF_ActPrices[factionid][i] = 135
CF_ActDescriptions[factionid][i] =
	"Heavy-armored mercenary.  Stands more beating than the standard mercenary, but is slightly less agile."
CF_ActUnlockData[factionid][i] = 2000
CF_ActTypes[factionid][i] = CF_ActorTypes.HEAVY
CF_ActPowers[factionid][i] = 7

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Patchbot"
CF_ActPresets[factionid][i] = "Patchbot"
CF_ActModules[factionid][i] = "untitled.rte"
CF_ActPrices[factionid][i] = 180
CF_ActDescriptions[factionid][i] =
	"Polished version of the slightly older Imperatus Combat robot model.  As its main feature, the robot is capable of repairing itself with picked up items, up to a near-perfect condition."
CF_ActUnlockData[factionid][i] = 2500
CF_ActTypes[factionid][i] = CF_ActorTypes.HEAVY
CF_ActPowers[factionid][i] = 8

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Laser Drone"
CF_ActPresets[factionid][i] = "Laser Drone"
CF_ActModules[factionid][i] = "untitled.rte"
CF_ActPrices[factionid][i] = 120
CF_ActDescriptions[factionid][i] =
	"Small robotic assault drone.  Fast, but armorless and weak.  Equipped with a drone-model Laser Capacitor."
CF_ActUnlockData[factionid][i] = 1500
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR
CF_ActPowers[factionid][i] = 6
CF_ActOffsets[factionid][i] = Vector(0, 12)

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Plasma Drone"
CF_ActPresets[factionid][i] = "Plasma Drone"
CF_ActModules[factionid][i] = "untitled.rte"
CF_ActPrices[factionid][i] = 160
CF_ActDescriptions[factionid][i] =
	"Lightly armored mobile assault drone.  It's manouverability is slightly more limited, but its' twin plasma casters pack a punch at close ranges."
CF_ActUnlockData[factionid][i] = 2500
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR
CF_ActPowers[factionid][i] = 7
CF_ActOffsets[factionid][i] = Vector(0, 12)

--[[ we don't need no tradestar drones!
i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Gatling Drone"
CF_ActPresets[factionid][i] = "Gatling Drone"
CF_ActModules[factionid][i] = "Base.rte"
CF_ActPrices[factionid][i] = 225
CF_ActDescriptions[factionid][i] = "Tradstar's Gatling Drone sports a machine gun plus a pair of fully automated surface to air missiles for bringing down any unwanted visitors above your landing zone."
CF_ActUnlockData[factionid][i] = 750
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR;
CF_ActPowers[factionid][i] = 3
CF_ActOffsets[factionid][i] = Vector(0,12)

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Medic Drone"
CF_ActPresets[factionid][i] = "Medic Drone"
CF_ActModules[factionid][i] = "untitled.rte"
CF_ActPrices[factionid][i] = 110
CF_ActDescriptions[factionid][i] = "Send this into the battlefield and place it near a unit to create a forcefield around it that heals nearby actors."
CF_ActUnlockData[factionid][i] = 500
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR;
CF_ActPowers[factionid][i] = 0
CF_ActOffsets[factionid][i] = Vector(0,12)
]]
--

-- Define buyable items available for purchase or unlocks
CF_ItmNames[factionid] = {}
CF_ItmPresets[factionid] = {}
CF_ItmModules[factionid] = {}
CF_ItmPrices[factionid] = {}
CF_ItmDescriptions[factionid] = {}
CF_ItmUnlockData[factionid] = {}
CF_ItmClasses[factionid] = {}
CF_ItmTypes[factionid] = {}
CF_ItmPowers[factionid] = {} -- AI will select weapons based on this value 1 - weakest, 10 toughest, 0 never use

-- Available weapon types
-- PISTOL, RIFLE, SHOTGUN, SNIPER, HEAVY, SHIELD, DIGGER, GRENADE

local i = 0
i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Light Digger"
CF_ItmPresets[factionid][i] = "Light Digger"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 10
CF_ItmDescriptions[factionid][i] =
	"Lightest in the digger family. Cheapest of them all and works as a nice melee weapon on soft targets."
CF_ItmUnlockData[factionid][i] = 0 -- 0 means available at start
CF_ItmTypes[factionid][i] = CF_WeaponTypes.DIGGER
CF_ItmPowers[factionid][i] = 1

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Medium Digger"
CF_ItmPresets[factionid][i] = "Medium Digger"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] =
	"Stronger digger. This one can pierce rocks with some effort and dig impressive tunnels and its melee weapon capabilities are much greater."
CF_ItmUnlockData[factionid][i] = 500
CF_ItmTypes[factionid][i] = CF_WeaponTypes.DIGGER
CF_ItmPowers[factionid][i] = 4

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Heavy Digger"
CF_ItmPresets[factionid][i] = "Heavy Digger"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 100
CF_ItmDescriptions[factionid][i] =
	"Heaviest and the most powerful of them all. Eats concrete with great hunger and allows you to make complex mining caves incredibly fast. Shreds anyone unfortunate who stand in its way."
CF_ItmUnlockData[factionid][i] = 1000
CF_ItmTypes[factionid][i] = CF_WeaponTypes.DIGGER
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Riot Shield"
CF_ItmPresets[factionid][i] = "Riot Shield"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 20
CF_ItmDescriptions[factionid][i] =
	"This metal shield provides excellent additional frontal protection to the user and it can stop numerous hits before breaking up."
CF_ItmUnlockData[factionid][i] = 500
CF_ItmClasses[factionid][i] = "HeldDevice"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHIELD
CF_ItmPowers[factionid][i] = 1

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Armored Shield"
CF_ItmPresets[factionid][i] = "Armored Shield"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] =
	"A heavyweight shield that stands quite a lot of beating before proving useless. That is, if you were man enough to drag a 100-pound plate of solid steel with you."
CF_ItmUnlockData[factionid][i] = 1000
CF_ItmClasses[factionid][i] = "HeldDevice"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHIELD
CF_ItmPowers[factionid][i] = 3

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Light Scanner"
CF_ItmPresets[factionid][i] = "Light Scanner"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 10
CF_ItmDescriptions[factionid][i] =
	"Lightest in the scanner family. Cheapest of them all and can only scan a small area."
CF_ItmUnlockData[factionid][i] = 150
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Medium Scanner"
CF_ItmPresets[factionid][i] = "Medium Scanner"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] = "Medium scanner. This scanner is stronger and can reveal a larger area."
CF_ItmUnlockData[factionid][i] = 250
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Heavy Scanner"
CF_ItmPresets[factionid][i] = "Heavy Scanner"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 70
CF_ItmDescriptions[factionid][i] = "Strongest scanner out of the three. Can reveal a large area."
CF_ItmUnlockData[factionid][i] = 450
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Wrench"
CF_ItmPresets[factionid][i] = "Wrench"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 10
CF_ItmDescriptions[factionid][i] =
	"Used for screwing bolts and stuff.  Fix allied robots and drones, or quickly tear apart the enemy's circuitry.  The latter is rarely easy, as the enemy would probably be aware of you screwing them."
CF_ItmUnlockData[factionid][i] = 600
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Med Shot"
CF_ItmPresets[factionid][i] = "Med Shot"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 10
CF_ItmDescriptions[factionid][i] = "A mix of medical sedatives that restore the health of human troops."
CF_ItmUnlockData[factionid][i] = 800
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Chem Buff"
CF_ItmPresets[factionid][i] = "Chem Buff"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 20
CF_ItmDescriptions[factionid][i] =
	"A shot of strong epinephrine mix that temporarily boosts the toughness of human troops."
CF_ItmUnlockData[factionid][i] = 1400
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "9mm Pistol"
CF_ItmPresets[factionid][i] = "9mm Pistol"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 5
CF_ItmDescriptions[factionid][i] = "Weak sidearm.  Draw this from your pocket as a last resort."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 1

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "10mm Pistol"
CF_ItmPresets[factionid][i] = "10mm Pistol"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 10
CF_ItmDescriptions[factionid][i] = "Standard sidearm.  It wont let you down when hanging for deer life."
CF_ItmUnlockData[factionid][i] = 200
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 2

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Laser Pistol"
CF_ItmPresets[factionid][i] = "Laser Pistol"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 15
CF_ItmDescriptions[factionid][i] = "Standard energy-based pew-pew pistol."
CF_ItmUnlockData[factionid][i] = 600
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 3

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Plasma Pistol"
CF_ItmPresets[factionid][i] = "Plasma Pistol"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 25
CF_ItmDescriptions[factionid][i] = "Light plasma-casting energy weapon, efficient only at close range."
CF_ItmUnlockData[factionid][i] = 1000
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 4

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "9mm SMG"
CF_ItmPresets[factionid][i] = "9mm SMG"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 25
CF_ItmDescriptions[factionid][i] = "Reliable automatic submachinegun.  Compact enough to be used as a sidearm."
CF_ItmUnlockData[factionid][i] = 800
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 4

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "10mm SMG"
CF_ItmPresets[factionid][i] = "10mm SMG"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] = "Automatic 10mm submachinegun.  Reliable all-around primary or secondary weapon."
CF_ItmUnlockData[factionid][i] = 1400
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 5

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Specialist SMG"
CF_ItmPresets[factionid][i] = "Specialist SMG"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 50
CF_ItmDescriptions[factionid][i] =
	"Customized 10mm Submachinegun featuring a short-range laser sight, suppressor and a double magazine bundle for swift reloading."
CF_ItmUnlockData[factionid][i] = 2400
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 6

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Laser SMG"
CF_ItmPresets[factionid][i] = "Laser SMG"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] = "Light machinegun-like weapon that shoots rapid laser beams."
CF_ItmUnlockData[factionid][i] = 1000
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 5

--[[
i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Wrench"
CF_ItmPresets[factionid][i] = "Wrench"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 5
CF_ItmDescriptions[factionid][i] = "Normally used for screwing, this convenient tool can now also be thrown."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmClasses[factionid][i] = "TDExplosive"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.GRENADE;
CF_ItmPowers[factionid][i] = 1
]]
--
i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Hybrid Grenade"
CF_ItmPresets[factionid][i] = "Hybrid Grenade"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 15
CF_ItmDescriptions[factionid][i] =
	"Tactical grenade with three different functions.  Switch between a toxic gas mode for organic targets, an electromagnetic pulser for mechanic targets, or just a standard explosive."
CF_ItmUnlockData[factionid][i] = 1800
CF_ItmClasses[factionid][i] = "TDExplosive"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.GRENADE
CF_ItmPowers[factionid][i] = 2

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Plasma Grenade"
CF_ItmPresets[factionid][i] = "Plasma Grenade"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 20
CF_ItmDescriptions[factionid][i] = "Powerful energy-based grenade."
CF_ItmUnlockData[factionid][i] = 800
CF_ItmClasses[factionid][i] = "TDExplosive"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.GRENADE
CF_ItmPowers[factionid][i] = 3

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Acid Bomb"
CF_ItmPresets[factionid][i] = "Acid Bomb"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 25
CF_ItmDescriptions[factionid][i] = "A canister filled with corrossive liquid.  Used for melting stuff."
CF_ItmUnlockData[factionid][i] = 1200
CF_ItmClasses[factionid][i] = "TDExplosive"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.GRENADE
CF_ItmPowers[factionid][i] = 4

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Laser Rifle"
CF_ItmPresets[factionid][i] = "Laser Rifle"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 45
CF_ItmDescriptions[factionid][i] = "Standard all-purpose energy weapon. Efficient in mid-range combat."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 5 --4

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Tri-Beam Laser"
CF_ItmPresets[factionid][i] = "Tri-Beam Laser"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 50
CF_ItmDescriptions[factionid][i] =
	"Laser Rifle model that shoots multiple beams at once instead of one, much like a shotgun."
CF_ItmUnlockData[factionid][i] = 1600
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHOTGUN
CF_ItmPowers[factionid][i] = 5

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Point Rifle"
CF_ItmPresets[factionid][i] = "Point Rifle"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] = "Standard issue light semi-automatic ballistic rifle."
CF_ItmUnlockData[factionid][i] = 400
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 5

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Enhanced Rifle"
CF_ItmPresets[factionid][i] = "Enhanced Rifle"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 60
CF_ItmDescriptions[factionid][i] =
	"Customized semi-automatic rifle model.  Features a long-range scope and a slightly larger magazine."
CF_ItmUnlockData[factionid][i] = 1800
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SNIPER
CF_ItmPowers[factionid][i] = 6

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Plasma Rifle"
CF_ItmPresets[factionid][i] = "Plasma Rifle"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 60
CF_ItmDescriptions[factionid][i] =
	"Old hi-tech plasma caster.  As slow as a mule, but with a kick to match.  Features single blast and spread fire modes."
CF_ItmUnlockData[factionid][i] = 600
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHOTGUN
CF_ItmPowers[factionid][i] = 6

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Laser Capacitor"
CF_ItmPresets[factionid][i] = "Laser Capacitor"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 60
CF_ItmDescriptions[factionid][i] = "Machinegun-like rapid laser with a moderately high ammo capacity."
CF_ItmUnlockData[factionid][i] = 1200
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Tesla Rifle"
CF_ItmPresets[factionid][i] = "Tesla Rifle"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 90
CF_ItmDescriptions[factionid][i] =
	"Portable lightning bolt caster.  Extremely deadly at close range, but as with every great power, comes a great loss of accuracy."
CF_ItmUnlockData[factionid][i] = 2200
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHOTGUN
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Victory Rifle"
CF_ItmPresets[factionid][i] = "Victory Rifle"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 75
CF_ItmDescriptions[factionid][i] = "Moderately strong and reliable long-range sniper rifle."
CF_ItmUnlockData[factionid][i] = 2400
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SNIPER
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Gauss Rifle"
CF_ItmPresets[factionid][i] = "Gauss Rifle"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 140
CF_ItmDescriptions[factionid][i] = "Long-range coil gun.  Can deal steady damage on enemy troops and crafts alike."
CF_ItmUnlockData[factionid][i] = 2000
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SNIPER
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Sawed-off 12-Gauge"
CF_ItmPresets[factionid][i] = "Sawed-off 12-Gauge"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 35
CF_ItmDescriptions[factionid][i] = "Sturdy Sawed-off 12-gauge shotgun with short barrel and no stock."
CF_ItmUnlockData[factionid][i] = 1200
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 5

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Shattergun"
CF_ItmPresets[factionid][i] = "Shattergun"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 90
CF_ItmDescriptions[factionid][i] =
	"Shotgun / grenade launcher hybrid.  Switch between shotgun sells, airburst shrapnel slugs, impact grenades and smoke grenades."
CF_ItmUnlockData[factionid][i] = 1800
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHOTGUN
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Flamethrower"
CF_ItmPresets[factionid][i] = "Flamethrower"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 100
CF_ItmDescriptions[factionid][i] = "Lightweight fuel spitter.  Use with caution, and from close range!"
CF_ItmUnlockData[factionid][i] = 1600
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Gatling Laser"
CF_ItmPresets[factionid][i] = "Gatling Laser"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 120
CF_ItmDescriptions[factionid][i] =
	"Devastating fully automatic laser caster.  Shreds enemies into pieces in seconds, but uses ammo very fast and reloading is slow."
CF_ItmUnlockData[factionid][i] = 2600
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Proto Launcher"
CF_ItmPresets[factionid][i] = "Proto Launcher"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 150
CF_ItmDescriptions[factionid][i] = "Simple and light single-shot rocket launcher."
CF_ItmUnlockData[factionid][i] = 2800
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Anti-Craft Device"
CF_ItmPresets[factionid][i] = "Anti-Craft Device"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 190
CF_ItmDescriptions[factionid][i] =
	"Rapid-fire homing rocket launcher.  Locks on to enemy crafts, but can be used as indirect rockets against infantry."
CF_ItmUnlockData[factionid][i] = 3200
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 9

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Enforcer Rifle"
CF_ItmPresets[factionid][i] = "Enforcer Rifle"
CF_ItmModules[factionid][i] = "untitled.rte"
CF_ItmPrices[factionid][i] = 90
CF_ItmDescriptions[factionid][i] = "Powerful fully automatic laser rifle with the latest heat-ray capacitor technology."
CF_ItmUnlockData[factionid][i] = 4000
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 8
