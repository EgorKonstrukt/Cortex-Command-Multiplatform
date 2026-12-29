function Create(self)
	self.animTimer = Timer()
	self.frameChangeTime = 100
	self.maxFrame = 13
	self.minFrame = 1
	self.Sharpness = 0

	local choice = math.random(1, 3)
	if choice == 1 then
		self.minFrame = 1
		self.maxFrame = 13
	elseif choice == 2 then
		self.minFrame = 1
		self.maxFrame = 5
	elseif choice == 3 then
		self.minFrame = 1
		self.maxFrame = 8
	end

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
		if self.maxFrame == 13 then
			self.Sharpness = 1
		elseif self.maxFrame == 5 then
			self.Sharpness = 2
		elseif self.maxFrame == 8 then
			self.Sharpness = 3
		end
	else
		if self.animTimer:IsPastSimMS(self.frameChangeTime) then
			self.Frame = self.Frame + 1
			self.animTimer:Reset()
		end
	end
end
