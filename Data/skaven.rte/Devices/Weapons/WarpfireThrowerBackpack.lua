function Create(self)
	self.parent = nil
	self.assigned = false
end

function Update(self)
	--
	if self.parent == nil and self.assigned ~= true then
		local possParent = MovableMan:GetMOFromID(self.Sharpness)
		if
			possParent ~= nil
			and MovableMan:IsActor(possParent)
			and ToAHuman(possParent).Head ~= nil
			and ToAHuman(possParent).Head.Sharpness == 1
		then
			self.parent = possParent
			ToAHuman(self.parent).Head.Sharpness = 3
			self.assigned = true
		else
			self.ToDelete = true
		end
	end
	if self.parent ~= nil and (MovableMan:IsActor(self.parent) == true) then
		--Hold position on user's back
		local flipped
		if self.parent.HFlipped then
			flipped = -1
		else
			flipped = 1
		end
		self.Pos = self.parent.Pos + Vector(-8 * flipped, -4):RadRotate(self.parent.RotAngle)
		self.RotAngle = self.parent.RotAngle
		self.HFlipped = self.parent.HFlipped
		self.PinStrength = 1000
		self.Vel = Vector(0, 0)
		self.HitsMOs = false
		--self.GetsHitByMOs = false;
		self:NotResting()
		self.RestThreshold = -1
		self.ToSettle = false
		self.IgnoresTeamHits = true

		--Ensure user's weapon has infinite ammo
		local user = ToAHuman(self.parent)
		if
			user.EquippedItem ~= nil
			and user.EquippedItem.ClassName == "HDFirearm"
			and user.EquippedItem.PresetName == "Warpfire Thrower"
			and (
				ToHDFirearm(user.EquippedItem).Magazine == nil
				or ToHDFirearm(user.EquippedItem).Magazine.PresetName == "Magazine Warpfire Thrower"
			)
		then
			ToHDFirearm(user.EquippedItem):SetNextMagazineName("Infinite Hose Warpfire Thrower")
			if
				ToHDFirearm(user.EquippedItem).Magazine ~= nil
				and ToHDFirearm(user.EquippedItem).Magazine.PresetName ~= "Infinite Hose Warpfire Thrower"
				and not ToHDFirearm(user.EquippedItem):DoneReloading()
			then
				-- print(ToHDFirearm(user.EquippedItem).Magazine.PresetName);
				ToHDFirearm(user.EquippedItem):Reload()
			end
		end
	else
		self.PinStrength = 0
		self.HitsMOs = true
		self.RestThreshold = 0
	end
end

function Destroy(self)
	if
		self.parent ~= nil
		and IsAHuman(self.parent)
		and ToAHuman(self.parent).Head ~= nil
		and ToAHuman(self.parent).Head.Sharpness == 3
	then
		ToAHuman(self.parent).Head.Sharpness = 1
	end
end
