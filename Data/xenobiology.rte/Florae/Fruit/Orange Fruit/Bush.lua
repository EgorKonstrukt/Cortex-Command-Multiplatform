function Create(self)
	self.animTimer = Timer()
	self.frameChangeTime = 300
	self.maxFrame = 7
	self.Sharpness = 0
	self.Length = 0

	local choice = math.random(1, 2)
	if choice == 1 then
		self.HFlipped = true
	elseif choice == 2 then
		self.HFlipped = false
	end

	local chance = math.random(1, 4)
	if chance == 1 then
		self.maxFrame = 1
		self.Length = 1
	elseif chance == 2 then
		self.maxFrame = 3
		self.Length = 2
	elseif chance == 3 then
		self.maxFrame = 5
		self.Length = 3
	elseif chance == 4 then
		self.maxFrame = 7
		self.Length = 4
	end
end

function Update(self)
	if self.Frame >= self.maxFrame then
		self.Frame = self.maxFrame
		self.Sharpness = self.Length
	else
		if self.animTimer:IsPastSimMS(self.frameChangeTime) then
			self.Frame = self.Frame + 1
			self.animTimer:Reset()
		end
	end
end
