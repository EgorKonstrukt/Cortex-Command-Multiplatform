local factionid = "Biohazard"
print("Loading " .. factionid)

CF_Factions[#CF_Factions + 1] = factionid

CF_FactionNames[factionid] = "Biohazard"
CF_FactionDescriptions[factionid] =
	"An influential research group dedicated to the development of biochemical technology. Their acid-based arsenal was especially projected to bring an extremely painful death to their enemies."
CF_FactionPlayable[factionid] = true

CF_RequiredModules[factionid] = { "biohazard.rte" }
-- Available values ORGANIC, SYNTHETIC
CF_FactionNatures[factionid] = CF_FactionTypes.ORGANIC

-- Define faction bonuses, in percents
-- Scan price reduction
CF_ScanBonuses[factionid] = 0
-- Relation points increase
CF_RelationsBonuses[factionid] = 10
-- New HQ build price reduction
CF_ExpansionBonuses[factionid] = 0
-- Gold per turn increase
CF_MineBonuses[factionid] = 0
-- Science per turn increase
CF_LabBonuses[factionid] = 30
-- Delivery time reduction
CF_AirfieldBonuses[factionid] = 0
-- Superweapon targeting reduction
CF_SuperWeaponBonuses[factionid] = 0
-- Unit price reduction
CF_FactoryBonuses[factionid] = 0
-- Body price reduction
CF_CloneBonuses[factionid] = 20
-- HP regeneration increase
CF_HospitalBonuses[factionid] = 30

-- Define brain unit
CF_Brains[factionid] = "Brain Robot"
CF_BrainModules[factionid] = "Base.rte"
CF_BrainClasses[factionid] = "AHuman"
CF_BrainPrices[factionid] = 500

-- Define dropship
CF_Crafts[factionid] = "Cocoon"
CF_CraftModules[factionid] = "biohazard.rte"
CF_CraftClasses[factionid] = "ACRocket"
CF_CraftPrices[factionid] = 180

-- Define superweapon script
CF_SuperWeaponScripts[factionid] = "UnmappedLands2.rte/SuperWeapons/NapalmBombing.lua"

-- Define buyable actors available for purchase or unlocks
CF_ActNames[factionid] = {}
CF_ActPresets[factionid] = {}
CF_ActModules[factionid] = {}
CF_ActPrices[factionid] = {}
CF_ActDescriptions[factionid] = {}
CF_ActUnlockData[factionid] = {}
CF_ActClasses[factionid] = {}
CF_ActTypes[factionid] = {}
CF_ActPowers[factionid] = {}
CF_ActOffsets[factionid] = {}

local i = 0
i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Biotroop Light"
CF_ActPresets[factionid][i] = "Biotroop Light"
CF_ActModules[factionid][i] = "biohazard.rte"
CF_ActPrices[factionid][i] = 140
CF_ActDescriptions[factionid][i] = "Unarmored and lighter version of the biotroop. Don't self-regenerates over time."
CF_ActUnlockData[factionid][i] = 0
CF_ActTypes[factionid][i] = CF_ActorTypes.LIGHT
CF_ActPowers[factionid][i] = 6

local i = 0
i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Biotroop Heavy"
CF_ActPresets[factionid][i] = "Biotroop Heavy"
CF_ActModules[factionid][i] = "biohazard.rte"
CF_ActPrices[factionid][i] = 180
CF_ActDescriptions[factionid][i] =
	"An artificial life form developed exclusively for war. Is very tough and self-regenerates over time while still wears its armor."
CF_ActUnlockData[factionid][i] = 1700
CF_ActTypes[factionid][i] = CF_ActorTypes.HEAVY
CF_ActPowers[factionid][i] = 6

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Acid Trap"
CF_ActPresets[factionid][i] = "Acid Trap"
CF_ActModules[factionid][i] = "biohazard.rte"
CF_ActPrices[factionid][i] = 60
CF_ActDescriptions[factionid][i] =
	"Put it inside your bunker. Make sure to put it anywhere above, to make it rain acid on top of intruders. Properly placeable only during bunker editor."
CF_ActUnlockData[factionid][i] = 800
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR
CF_ActPowers[factionid][i] = 0

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Infector"
CF_ActPresets[factionid][i] = "Infector"
CF_ActModules[factionid][i] = "biohazard.rte"
CF_ActPrices[factionid][i] = 120
CF_ActDescriptions[factionid][i] =
	"A virulent unit created to cause chaos by blowing clouds of corrosive gas. Its huge gas stock allows it to fire for very long time."
CF_ActUnlockData[factionid][i] = 1200
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR
CF_ActPowers[factionid][i] = 4

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Gatling Drone"
CF_ActPresets[factionid][i] = "Gatling Drone"
CF_ActModules[factionid][i] = "Base.rte"
CF_ActPrices[factionid][i] = 225
CF_ActDescriptions[factionid][i] =
	"Tradstar's Gatling Drone sports a machine gun plus a pair of fully automated surface to air missiles for bringing down any unwanted visitors above your landing zone."
CF_ActUnlockData[factionid][i] = 750
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR
CF_ActPowers[factionid][i] = 3
CF_ActOffsets[factionid][i] = Vector(0, 12)

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Medic Drone"
CF_ActPresets[factionid][i] = "Medic Drone"
CF_ActModules[factionid][i] = "Coalition.rte"
CF_ActPrices[factionid][i] = 110
CF_ActDescriptions[factionid][i] =
	"Send this into the battlefield and place it near a unit to create a forcefield around it that heals nearby actors."
CF_ActUnlockData[factionid][i] = 500
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR
CF_ActPowers[factionid][i] = 0
CF_ActOffsets[factionid][i] = Vector(0, 12)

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
CF_ItmUnlockData[factionid][i] = 1500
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
CF_ItmNames[factionid][i] = "Light Scanner"
CF_ItmPresets[factionid][i] = "Light Scanner"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 10
CF_ItmDescriptions[factionid][i] =
	"Lightest in the scanner family. Cheapest of them all and can only scan a small area."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Medium Scanner"
CF_ItmPresets[factionid][i] = "Medium Scanner"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] = "Medium scanner. This scanner is stronger and can reveal a larger area."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Heavy Scanner"
CF_ItmPresets[factionid][i] = "Heavy Scanner"
CF_ItmModules[factionid][i] = "Base.rte"
CF_ItmPrices[factionid][i] = 70
CF_ItmDescriptions[factionid][i] = "Strongest scanner out of the three. Can reveal a large area."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Tl01 Thruster"
CF_ItmPresets[factionid][i] = "Tl01 Thruster"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] =
	"The Tl01 Thruster is a helping device for heavy units. Aim at some direction and fire to jump to the location."
CF_ItmUnlockData[factionid][i] = 200
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Tl02 Digger"
CF_ItmPresets[factionid][i] = "Tl02 Digger"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 50
CF_ItmDescriptions[factionid][i] = "A digger that works on little bursts to don't overheat."
CF_ItmUnlockData[factionid][i] = 200
CF_ItmTypes[factionid][i] = CF_WeaponTypes.DIGGER
CF_ItmPowers[factionid][i] = 3

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Ac01 Sprayer"
CF_ItmPresets[factionid][i] = "Ac01 Sprayer"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 30
CF_ItmDescriptions[factionid][i] = "A one-hand acid sprayer. Good at close combats."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 3

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Cp01 Machinegun"
CF_ItmPresets[factionid][i] = "Cp01 Machinegun"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 60
CF_ItmDescriptions[factionid][i] =
	"A machine gun that shoots acid capsules. When the capsule breaks it releases the acid confined within."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 5

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Cp02 Launcher"
CF_ItmPresets[factionid][i] = "Cp02 Launcher"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 70
CF_ItmDescriptions[factionid][i] = "The Cp02 Launcher is a light explosive weapon that throws explosive acid capsules."
CF_ItmUnlockData[factionid][i] = 800
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 6

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Gs01 Blower"
CF_ItmPresets[factionid][i] = "Gs01 Blower"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 90
CF_ItmDescriptions[factionid][i] =
	"This cruel weapon throws blows of a corrosive gas. The gas remains active for some time, melting every thing that cross it's path."
CF_ItmUnlockData[factionid][i] = 1300
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHOTGUN
CF_ItmPowers[factionid][i] = 6

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Ac02 Burst"
CF_ItmPresets[factionid][i] = "Ac02 Burst"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 110
CF_ItmDescriptions[factionid][i] =
	"The bigger version of the acid sprayer. Can launch large amounts of acid at pretty impressive distances."
CF_ItmUnlockData[factionid][i] = 1600
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Gs02 Sniper"
CF_ItmPresets[factionid][i] = "Gs02 Sniper"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 130
CF_ItmDescriptions[factionid][i] =
	"A sniper rifle that shoots capsules full of a corrosive gas. When the capsule breaks it releases the gas."
CF_ItmUnlockData[factionid][i] = 2000
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SNIPER
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Cp03 Autocannon"
CF_ItmPresets[factionid][i] = "Cp03 Autocannon"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 150
CF_ItmDescriptions[factionid][i] =
	"An automatic cannon that shoots big acid capsules. Melt your enemies down in very little time!"
CF_ItmUnlockData[factionid][i] = 2500
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Ms01 Rainfall"
CF_ItmPresets[factionid][i] = "Ms01 Rainfall"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 150
CF_ItmDescriptions[factionid][i] =
	"The Ms01 Rainfall gives a whole new meaning to the acid rain concept. Its rocket releases a cloud of gas that precipitates into an acid storm! This rain is sure to ruin more than clothes..."
CF_ItmUnlockData[factionid][i] = 2500
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Ex01 Melter"
CF_ItmPresets[factionid][i] = "Ex01 Melter"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 10
CF_ItmDescriptions[factionid][i] = "A grenade that explodes on impact throwing acid all over the place."
CF_ItmUnlockData[factionid][i] = 200
CF_ItmClasses[factionid][i] = "TDExplosive"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.GRENADE
CF_ItmPowers[factionid][i] = 2

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Ex02 Toxic"
CF_ItmPresets[factionid][i] = "Ex02 Toxic"
CF_ItmModules[factionid][i] = "biohazard.rte"
CF_ItmPrices[factionid][i] = 15
CF_ItmDescriptions[factionid][i] = "A grenade that emits clouds of a corrosive gas after 4 seconds."
CF_ItmUnlockData[factionid][i] = 400
CF_ItmClasses[factionid][i] = "TDExplosive"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.GRENADE
CF_ItmPowers[factionid][i] = 4
