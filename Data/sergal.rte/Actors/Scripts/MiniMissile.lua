function Create(self)
	self.lifeTimer = Timer()
	self.lifeTime = 500
end

function Update(self)
	if self.lifeTimer:IsPastSimMS(self.lifeTime) then
		self:GibThis()
	end
end
