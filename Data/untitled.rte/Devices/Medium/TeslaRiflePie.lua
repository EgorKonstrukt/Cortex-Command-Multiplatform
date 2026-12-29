function TeslaRifleBolt(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Magazine Tesla Rifle Bolt"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end

function TeslaRifleBall(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Magazine Tesla Rifle Ball"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end
