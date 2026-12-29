function Create(self)
	self.animTimer = Timer()
	self.DestroyTimer = Timer()
	self.frameChangeTime = 200
	self.DestroyTime = math.random(6000, 10000)
	self.maxFrame = 11
	self.minFrame = 1
	self.Sharpness = 0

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

	if self.DestroyTimer:IsPastSimMS(self.DestroyTime) then
		self:GibThis()
	end
end
