function Create(self)
	self.stopTimer = Timer()
end
function Update(self)
	if self.stopTimer:IsPastSimMS(25) then
		self.Vel = self.Vel / 1.04
		self.AngularVel = self.AngularVel / 1.8
		self.stopTimer:Reset()
	end
end
