function Create(self)
	self.lifeTimer = Timer()
end

function Update(self)
	if self.lifeTimer:IsPastSimMS(250) then
		self:GibThis()
	end
end
