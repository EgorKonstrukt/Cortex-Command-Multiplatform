function Gun(actor)
	local gun = ToACrab(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Scout Drone Gun Magazine"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end

function Sonar(actor)
	local gun = ToACrab(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Scout Drone Sonar Magazine"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end
