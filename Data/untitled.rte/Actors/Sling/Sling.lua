function Create(self)
	--The visible inventory system was originally thought of by Lizard, made by Azukki, optimized by Roast Veg, and then modified to better utilize b25's features by Azukki, with a helpful tip from CC48, now borrowed in a B27 mod by 4zK

	--"Define your weapons here by following the pattern. The number relates to the sprite frame and display priority. Big guns go in the latter entries and frames"
	--"You could also define extra information about the weapon in new categories if you need it."

	self.Back = {}

	self.Back[1] = {}
	self.Back[1]["PresetName"] = "Tri-Beam Laser"

	self.Back[2] = {}
	self.Back[2]["PresetName"] = "Laser Rifle"

	self.Back[3] = {}
	self.Back[3]["PresetName"] = "Point Rifle"

	self.Back[4] = {}
	self.Back[4]["PresetName"] = "Laser Capacitor"

	self.Back[5] = {}
	self.Back[5]["PresetName"] = "Adv. Kalash"

	self.Back[6] = {}
	self.Back[6]["PresetName"] = "Enhanced Rifle"

	self.Back[7] = {}
	self.Back[7]["PresetName"] = "Plasma Rifle"

	self.Back[8] = {}
	self.Back[8]["PresetName"] = "Enforcer Rifle"

	self.Back[9] = {}
	self.Back[9]["PresetName"] = "Tesla Rifle"

	self.Back[10] = {}
	self.Back[10]["PresetName"] = "Proto Launcher"

	self.Back[11] = {}
	self.Back[11]["PresetName"] = "Shattergun"

	self.Back[12] = {}
	self.Back[12]["PresetName"] = "Victory Rifle"

	self.Back[13] = {}
	self.Back[13]["PresetName"] = "Gauss Rifle"

	self.Back[14] = {}
	self.Back[14]["PresetName"] = "Flamethrower"

	self.Back[15] = {}
	self.Back[15]["PresetName"] = "Gatling Laser"

	self.Back[16] = {}
	self.Back[16]["PresetName"] = "Anti-Craft Device"

	-- frame 17 is the flamethrower tank
end

function Update(self)
	self.rootofdevice = MovableMan:GetMOFromID(self.RootID)
	if self.rootofdevice then
		if self.rootofdevice:IsActor() then
			self.operator = ToAHuman(self.rootofdevice)
			self.holding = self.operator.EquippedItem

			self.Frame = 0

			if self.holding ~= nil then
				if self.holding.PresetName == "Flamethrower" then
					if ToHDFirearm(self.holding).Magazine == nil then
						self.Frame = 0
					else
						self.Frame = 17
					end
				elseif self.holding.PresetName ~= "Flamethrower" then
					if self.operator:IsInventoryEmpty() == false and self.holding ~= nil then
						for c = 1, #self.Back do
							if
								self.operator:HasObject(self.Back[c]["PresetName"])
								and self.holding.PresetName ~= self.Back[c]["PresetName"]
							then
								self.Frame = c
							end
						end
					end
				end
			end
		end
	end
end
