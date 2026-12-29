local factionid = "Hunters"
print("Loading " .. factionid)

CF_Factions[#CF_Factions + 1] = factionid

CF_FactionNames[factionid] = "Hunters"
CF_FactionDescriptions[factionid] =
	"The Hunters was once the army of a dictatorial planet now destroyed by its conflicts. With their great number of strategic weapons, they can take advantage of almost every situation."
CF_FactionPlayable[factionid] = true

CF_RequiredModules[factionid] = { "Hunters.rte" }
-- Available values ORGANIC, SYNTHETIC
CF_FactionNatures[factionid] = CF_FactionTypes.ORGANIC

-- Define faction bonuses, in percents
-- Scan price reduction
CF_ScanBonuses[factionid] = 50
-- Relation points increase
CF_RelationsBonuses[factionid] = 0
-- New HQ build price reduction
CF_ExpansionBonuses[factionid] = 0
-- Gold per turn increase
CF_MineBonuses[factionid] = 10
-- Science per turn increase
CF_LabBonuses[factionid] = 0
-- Delivery time reduction
CF_AirfieldBonuses[factionid] = 30
-- Superweapon targeting reduction
CF_SuperWeaponBonuses[factionid] = 0
-- Unit price reduction
CF_FactoryBonuses[factionid] = 0
-- Body price reduction
CF_CloneBonuses[factionid] = 0
-- HP regeneration increase
CF_HospitalBonuses[factionid] = 0

-- Define brain unit
CF_Brains[factionid] = "Brain Robot"
CF_BrainModules[factionid] = "Base.rte"
CF_BrainClasses[factionid] = "AHuman"
CF_BrainPrices[factionid] = 500

-- Define dropship
CF_Crafts[factionid] = "Eagle"
CF_CraftModules[factionid] = "Hunters.rte"
CF_CraftClasses[factionid] = "ACDropShip"
CF_CraftPrices[factionid] = 300

-- Define superweapon script
CF_SuperWeaponScripts[factionid] = "UnmappedLands2.rte/SuperWeapons/Bombing.lua"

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
CF_ActNames[factionid][i] = "Masked Man"
CF_ActPresets[factionid][i] = "Masked Man"
CF_ActModules[factionid][i] = "Hunters.rte"
CF_ActPrices[factionid][i] = 130
CF_ActDescriptions[factionid][i] = "Swift and light, the masked man is the standard unit of the hunters."
CF_ActUnlockData[factionid][i] = 0
CF_ActTypes[factionid][i] = CF_ActorTypes.LIGHT
CF_ActPowers[factionid][i] = 4

local i = 0
i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Black Guard"
CF_ActPresets[factionid][i] = "Black Guard"
CF_ActModules[factionid][i] = "Hunters.rte"
CF_ActPrices[factionid][i] = 150
CF_ActDescriptions[factionid][i] =
	"The Black Guard is the heavy unit of the Hunters. Has good armor at the cost of some movement capability."
CF_ActUnlockData[factionid][i] = 1000
CF_ActTypes[factionid][i] = CF_ActorTypes.HEAVY
CF_ActPowers[factionid][i] = 4

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Scout Drone"
CF_ActPresets[factionid][i] = "Scout Drone"
CF_ActModules[factionid][i] = "Hunters.rte"
CF_ActPrices[factionid][i] = 100
CF_ActDescriptions[factionid][i] =
	"A fast drone with good armor, flight capability and equipped with a sonar that can also function as a short range weapon. Very useful at recognition tasks."
CF_ActUnlockData[factionid][i] = 1500
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.ARMOR
CF_ActPowers[factionid][i] = 0

i = #CF_ActNames[factionid] + 1
CF_ActNames[factionid][i] = "Watcher"
CF_ActPresets[factionid][i] = "Watcher"
CF_ActModules[factionid][i] = "Hunters.rte"
CF_ActPrices[factionid][i] = 200
CF_ActDescriptions[factionid][i] = "A sniper turret to defend key positions."
CF_ActUnlockData[factionid][i] = 2500
CF_ActClasses[factionid][i] = "ACrab"
CF_ActTypes[factionid][i] = CF_ActorTypes.TURRET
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
CF_ItmNames[factionid][i] = "Drill"
CF_ItmPresets[factionid][i] = "Drill"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 90
CF_ItmDescriptions[factionid][i] =
	"Works as a very slow digger, but is perfect to make a hole through hard materials or to be used as a melee weapon."
CF_ItmUnlockData[factionid][i] = 1000
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 4

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Sonar"
CF_ItmPresets[factionid][i] = "Sonar"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] = "A very long range scanner, but can't reveal nothing beyond walls."
CF_ItmUnlockData[factionid][i] = 300
CF_ItmTypes[factionid][i] = CF_WeaponTypes.TOOL
CF_ItmPowers[factionid][i] = 0

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Wasp"
CF_ItmPresets[factionid][i] = "Wasp"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 10
CF_ItmDescriptions[factionid][i] = "The standart pistol of the Hunters. Not very powerfull, but fast and precise."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 1

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Light Crossbow"
CF_ItmPresets[factionid][i] = "Light Crossbow"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 30
CF_ItmDescriptions[factionid][i] =
	"A reliable hand gun that shoots pearcing metal needles and provides some good frontal protection."
CF_ItmUnlockData[factionid][i] = 500
CF_ItmTypes[factionid][i] = CF_WeaponTypes.PISTOL
CF_ItmPowers[factionid][i] = 3

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Predator"
CF_ItmPresets[factionid][i] = "Predator"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 40
CF_ItmDescriptions[factionid][i] =
	"The old and good shotgun. Comes with 4 bullets per clip. Perfect for blowing up your target's heads for a cheap price."
CF_ItmUnlockData[factionid][i] = 700
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHOTGUN
CF_ItmPowers[factionid][i] = 4

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Phantom"
CF_ItmPresets[factionid][i] = "Phantom"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 55
CF_ItmDescriptions[factionid][i] =
	"An accurate machinegun with an extremely fast fire rate and reload time. Has a small clip size."
CF_ItmUnlockData[factionid][i] = 0
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 6

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Ricochet Gun"
CF_ItmPresets[factionid][i] = "Ricochet Gun"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 90
CF_ItmDescriptions[factionid][i] =
	"A very effective machine gun that shoots bounce or sharp bullets. Switch between the two types through the buttons on the Pie Menu."
CF_ItmUnlockData[factionid][i] = 1500
CF_ItmTypes[factionid][i] = CF_WeaponTypes.RIFLE
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Frag Launcher"
CF_ItmPresets[factionid][i] = "Frag Launcher"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 90
CF_ItmDescriptions[factionid][i] =
	"A nice grenade launcher that shoots big bouncing frag bombs! Has only one shot per clip, but the fast reload time compensates for it."
CF_ItmUnlockData[factionid][i] = 1500
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Backstab"
CF_ItmPresets[factionid][i] = "Backstab"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 130
CF_ItmDescriptions[factionid][i] =
	"The Backstab is a cannon especialy designed to take down foes from dificult angles. It blast spreads mainly to the sides so just shoot in a wall next to your target."
CF_ItmUnlockData[factionid][i] = 2000
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 7

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Hawk"
CF_ItmPresets[factionid][i] = "Hawk"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 140
CF_ItmDescriptions[factionid][i] =
	"Good both for close and distant ranges, the Hawk is kind of a mix between a sniper rifle and a shotgun."
CF_ItmUnlockData[factionid][i] = 2200
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SNIPER
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Shockwave"
CF_ItmPresets[factionid][i] = "Shockwave"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 140
CF_ItmDescriptions[factionid][i] =
	"An awesome close/medium range weapon. Destroy your enemies with powerful sound waves! Can also be used as a small range sonar, but be careful to don't let it overheat!"
CF_ItmUnlockData[factionid][i] = 2300
CF_ItmTypes[factionid][i] = CF_WeaponTypes.SHOTGUN
CF_ItmPowers[factionid][i] = 8

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Heavy Crossbow"
CF_ItmPresets[factionid][i] = "Heavy Crossbow"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 150
CF_ItmDescriptions[factionid][i] =
	"The Heavy Crossbow would probably be only a regular bazooka if was not for that huge frontal metalic shield that allows you to tear your enemys to pieces without worring about getting shot. Expensive? Yes, but worth it!"
CF_ItmUnlockData[factionid][i] = 2700
CF_ItmTypes[factionid][i] = CF_WeaponTypes.HEAVY
CF_ItmPowers[factionid][i] = 9

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Layer Grenade"
CF_ItmPresets[factionid][i] = "Layer Grenade"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 15
CF_ItmDescriptions[factionid][i] = "A grenade with explosive layers that blow up 3 times in a quick succession."
CF_ItmUnlockData[factionid][i] = 250
CF_ItmClasses[factionid][i] = "TDExplosive"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.GRENADE
CF_ItmPowers[factionid][i] = 2

i = #CF_ItmNames[factionid] + 1
CF_ItmNames[factionid][i] = "Portable Turret Bomb"
CF_ItmPresets[factionid][i] = "Portable Turret Bomb"
CF_ItmModules[factionid][i] = "Hunters.rte"
CF_ItmPrices[factionid][i] = 70
CF_ItmDescriptions[factionid][i] = "A bomb that creates a hovering defensive turret when explodes."
CF_ItmUnlockData[factionid][i] = 1200
CF_ItmClasses[factionid][i] = "TDExplosive"
CF_ItmTypes[factionid][i] = CF_WeaponTypes.GRENADE
CF_ItmPowers[factionid][i] = 4
