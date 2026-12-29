function Create(self)
	self.stopTimer = Timer()
end
function Update(self)
	if self.stopTimer:IsPastSimMS(40) then
		self.Vel = self.Vel / 1.1
		self.stopTimer:Reset()
	end
end
