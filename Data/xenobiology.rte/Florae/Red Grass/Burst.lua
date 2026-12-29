function Create(self)
	--self.animTimer = Timer()

	--self.frameChangeTime = 100 -- This is the time interval between changing frames (In miliseconds).

	--self.maxFrame = 12 -- This is the frame at which you want the animation to stop at.
end

function Update(self)
	--if self.Frame >= self.maxFrame then
	---	self.Frame = self.maxFrame
	--else
	--	if self.animTimer:IsPastSimMS(self.frameChangeTime) then
	--		self.Frame = self.Frame + 1
	--		self.animTimer:Reset()
	--	end
	--endz
	if self.Frame >= 3 then
		self.ToSettle = true
	end
end
