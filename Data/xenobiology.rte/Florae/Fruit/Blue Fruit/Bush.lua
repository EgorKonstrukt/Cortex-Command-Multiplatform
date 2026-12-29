function Create(self)
	self.animTimer = Timer()
	self.frameChangeTime = 100
	self.maxFrame = 7
	self.minFrame = 1
	self.Sharpness = 0
end

function Update(self)
	if self.Frame >= self.maxFrame then
		self.Frame = self.maxFrame
		self.Sharpness = 1
	else
		if self.animTimer:IsPastSimMS(self.frameChangeTime) then
			self.Frame = self.Frame + 1
			self.animTimer:Reset()
		end
	end
end
