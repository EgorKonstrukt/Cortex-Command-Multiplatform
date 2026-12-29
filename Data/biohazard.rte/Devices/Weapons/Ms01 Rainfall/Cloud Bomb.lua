function Create(self)
	self.gibTimer = Timer()
end
function Update(self)
	if self.gibTimer:IsPastSimMS(30) then
		self:GibThis()
	end
end
