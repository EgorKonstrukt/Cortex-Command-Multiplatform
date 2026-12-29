dofile("Base.rte/Constants.lua")
require("AI/NativeHumanAI")

function Create(self)
	self.AI = NativeHumanAI:Create(self)
end

function UpdateAI(self)
	self.AI:Update(self)
	if
		self.EquippedItem ~= nil
		and ToHDFirearm(self.EquippedItem) ~= nil
		and self.EquippedItem.PresetName ~= "Skaven Glaive"
		and self.EquippedItem.PresetName ~= "Skaven Sword"
		and self.EquippedItem.PresetName ~= "Skaven Shield"
		and self.EquippedItem.PresetName ~= "Shovel"
		and self.EquippedItem.PresetName ~= "Stone"
	then
		ActivityMan:GetActivity():ChangeTeamFunds(ToHDFirearm(self.EquippedItem):GetGoldValue(0, 1, 1), self.Team)
		self.EquippedItem.ToDelete = true
	end
end

function Destroy(self)
	self.AI:Destroy(self)
end
