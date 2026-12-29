function Create(self)
	self.animTimer = Timer()

	self.frameChangeTime = 100
	self.Scale = 0
	self.maxFrame = 7
	self.minFrame = 1
end

function Update(self)
	if not self.Parent then
		for i = 1, MovableMan:GetMOIDCount() - 1 do
			local mo = MovableMan:GetMOFromID(i)
			if mo.PresetName == "Red Bush" then
			end
			if mo.PresetName == "Red Bush" and mo.RootID == self.RootID then
				self.Parent = ToMovableObject(mo)
				break
			end
		end
	end

	if self.Parent then
		if self.Parent.PresetName == "Red Bush" and self.Parent.ID ~= 255 then
			if self.Parent.Sharpness == 3 then
				local chance = math.random(0.7, 1)
				self.Scale = chance
				if self.Frame >= self.maxFrame then
					self.Frame = self.maxFrame
				else
					if self.animTimer:IsPastSimMS(self.frameChangeTime) then
						self.Frame = self.Frame + 1
						self.animTimer:Reset()
					end
				end
			end
		else
			self.ToDelete = true
		end
	end
end
