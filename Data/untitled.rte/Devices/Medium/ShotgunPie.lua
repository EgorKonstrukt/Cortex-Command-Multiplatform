function ShattergunStandard(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Magazine Shattergun"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end

function ShattergunStandardB(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Magazine Shattergun B"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end

function ShattergunAirburst(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Magazine Shattergun Airburst"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end

function ShattergunGrenade(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Magazine Shattergun Grenade"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end

function ShattergunSmoke(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)
		local magSwitchName = "Magazine Shattergun Smoke Grenade"
		if gun.Magazine == nil or (gun.Magazine ~= nil and gun.Magazine.PresetName ~= magSwitchName) then
			gun:SetNextMagazineName(magSwitchName)
			gun:Reload()
		end
	end
end
