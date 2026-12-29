function PointRifleSemi(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)

		-- some bonuses for with lower rate semi-automatic fire

		gun.SharpLength = 300
		gun.RateOfFire = 300
		gun.FullAuto = false
		gun.ShakeRange = 5
		gun.SharpShakeRange = 1

		sfx = CreateAEmitter("Dry Click Sound", "Untitled.rte")
		sfx.Pos = gun.Pos
		MovableMan:AddParticle(sfx)
	end
end

function PointRifleAuto(actor)
	local gun = ToAHuman(actor).EquippedItem
	if gun ~= nil then
		local gun = ToHDFirearm(gun)

		-- some penalties along with higher rate automatic fire

		gun.SharpLength = 200
		gun.RateOfFire = 600
		gun.FullAuto = true
		gun.ShakeRange = 8
		gun.SharpShakeRange = 4

		sfx = CreateAEmitter("Dry Click Sound", "Untitled.rte")
		sfx.Pos = gun.Pos
		MovableMan:AddParticle(sfx)
	end
end
