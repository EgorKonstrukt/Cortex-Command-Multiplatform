function Create(self)
	--The visible inventory system was originally made by Azukki, optimized by Roast Veg, and then modified to better utilize b25's features by Azukki, now borrowed in a B27 mod by 4zK

	--"Define your weapons here by following the pattern. The number relates to the sprite frame and display priority. Big guns go in the latter entries and frames"
	--"You could also define extra information about the weapon in new categories if you need it."

	self.Side = {}

	self.Side[1] = {}
	self.Side[1]["PresetName"] = "9mm Pistol"

	self.Side[2] = {}
	self.Side[2]["PresetName"] = "10mm Pistol"

	self.Side[3] = {}
	self.Side[3]["PresetName"] = "Laser Pistol"

	self.Side[4] = {}
	self.Side[4]["PresetName"] = "Specialist Pistol"

	self.Side[5] = {}
	self.Side[5]["PresetName"] = "Sawed-off 12-Gauge"

	self.Side[6] = {}
	self.Side[6]["PresetName"] = "9mm SMG"

	self.Side[7] = {}
	self.Side[7]["PresetName"] = "Silenced 9mm SMG"

	self.Side[8] = {}
	self.Side[8]["PresetName"] = "Plasma Pistol"

	self.Side[9] = {}
	self.Side[9]["PresetName"] = "Laser SMG"

	self.Side[10] = {}
	self.Side[10]["PresetName"] = "10mm SMG"

	self.Side[11] = {}
	self.Side[11]["PresetName"] = "Specialist SMG"
end

function Update(self)
	self.rootofdevice = MovableMan:GetMOFromID(self.RootID)
	if self.rootofdevice then
		if self.rootofdevice:IsActor() then
			self.operator = ToAHuman(self.rootofdevice)
			self.holding = self.operator.EquippedItem

			self.Frame = 0

			if self.operator:IsInventoryEmpty() == false and self.holding ~= nil then
				for c = 1, #self.Side do
					if
						self.operator:HasObject(self.Side[c]["PresetName"])
						and self.holding.PresetName ~= self.Side[c]["PresetName"]
					then
						self.Frame = c
					end
				end
			end
		end
	end
end
