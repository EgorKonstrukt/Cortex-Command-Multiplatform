function Create(self)
	self.changeTimer = Timer()
end
function Update(self)
	if self:IsActivated() == true and self.changeTimer:IsPastSimMS(50) then
		self:SetNextFrame()
		self.changeTimer:Reset()
	end
end
