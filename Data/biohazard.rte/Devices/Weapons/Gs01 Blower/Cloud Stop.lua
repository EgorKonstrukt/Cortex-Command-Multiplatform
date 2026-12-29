function Create(self)
	self.stopTimer = Timer()
end
function Update(self)
	if self.stopTimer:IsPastSimMS(50) then
		self.AngularVel = self.AngularVel / 3
		self.stopTimer:Reset()
	end
end
