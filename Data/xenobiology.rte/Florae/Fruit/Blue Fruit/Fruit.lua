function Create(self)
	self.animTimer = Timer()

	self.frameChangeTime = math.random(100, 300)
	self.Scale = 0
	self.MaxScale = 1.5
	self.maxFrame = 7
	self.minFrame = 1
end

function Update(self)
	if not self.Parent then
		for i = 1, MovableMan:GetMOIDCount() - 1 do
			local mo = MovableMan:GetMOFromID(i)
			if mo.PresetName == "Blue Bush" then
			end
			if mo.PresetName == "Blue Bush" and mo.RootID == self.RootID then
				self.Parent = ToMovableObject(mo)
				break
			end
		end
	end

	if self.Parent then
		if self.Parent.PresetName == "Blue Bush" and self.Parent.ID ~= 255 then
			if self.Parent.Sharpness == 1 then
				if self.Frame >= self.maxFrame then
					self.Frame = self.maxFrame
				else
					if self.animTimer:IsPastSimMS(self.frameChangeTime) then
						self.Frame = self.Frame + 1
						if self.Scale <= self.MaxScale then
							self.Scale = self.Scale + 0.125
						end
						self.animTimer:Reset()
					end
				end
			end
		else
			self.ToDelete = true
		end
	end
end
