function Create(self)
	self.timer = Timer()
end
function Update(self)
	if self.timer:IsPastSimMS(4000) then
		self:GibThis()
	end
end
