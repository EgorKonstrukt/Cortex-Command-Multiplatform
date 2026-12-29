function Create(self)
	self.stopTimer = Timer()
end
function Update(self)
	if self.stopTimer:IsPastSimMS(20) then
		self.Vel = self.Vel / 1.05
		self.AngularVel = self.AngularVel / 1.8
		self.stopTimer:Reset()
	end
end
