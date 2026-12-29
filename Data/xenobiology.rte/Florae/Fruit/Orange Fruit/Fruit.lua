function Create(self)
	self.animTimer = Timer()
	self.frameChangeTime = 300
	self.Scale = 0
	self.maxframe = 4
	self.minframe = 1

	local choice = math.random(1, 2)
	if choice == 1 then
		self.HFlipped = true
	elseif choice == 2 then
		self.HFlipped = false
	end

	local angle = math.random(1, 2)
	if angle == 1 then
		RotAngle = -0.5
	elseif angle == 2 then
		RotAngle = 0.5
	end

	local chance = math.random(1, 4)
	if chance == 1 then
		self.minframe = 0
		self.maxframe = 4
	elseif chance == 2 then
		self.minframe = 5
		self.maxframe = 9
	elseif chance == 3 then
		self.minframe = 10
		self.maxframe = 14
	elseif chance == 4 then
		self.minframe = 15
		self.maxframe = 19
	end
end

function Update(self)
	if not self.Parent then
		for i = 1, MovableMan:GetMOIDCount() - 1 do
			local mo = MovableMan:GetMOFromID(i)
			if mo.PresetName == "Orange Bush" then
			end
			if mo.PresetName == "Orange Bush" and mo.RootID == self.RootID then
				self.Parent = ToMovableObject(mo)
				break
			end
		end
	end

	if self.Parent then
		if self.Parent.PresetName == "Orange Bush" and self.Parent.ID ~= 255 then
			if self.Parent.Sharpness >= 1 then
				if self.Parent.Sharpness == 1 then
					self.Pos = self.Pos + Vector(0, -13)
				elseif self.Parent.Sharpness == 2 then
					self.Pos = self.Pos + Vector(0, -9)
				elseif self.Parent.Sharpness == 3 then
					self.Pos = self.Pos + Vector(0, -6)
				elseif self.Parent.Sharpness == 4 then
					self.Pos = self.Pos
				end
				self.Scale = 1
				if self.minframe >= self.maxframe then
					self.minframe = self.maxframe
				else
					if self.animTimer:IsPastSimMS(self.frameChangeTime) then
						self.minframe = self.minframe + 1
						self.animTimer:Reset()
					end
				end
			end
		else
			self.ToDelete = true
		end
	end
	self.Frame = self.minframe
end
