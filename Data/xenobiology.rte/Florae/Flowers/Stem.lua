function Create(self)
	self.animTimer = Timer()
	self.frameChangeTime = 100
	self.maxFrame = 5
	self.minFrame = 1
	self.Sharpness = 0
	self.Scale = math.random(0.8, 1.3)

	local chance = math.random(1, 2)
	if chance == 1 then
		self.HFlipped = true
	elseif chance == 2 then
		self.HFlipped = false
	end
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
