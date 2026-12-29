function Create(self)
	self.timer = Timer()
end
function Update(self)
	if self.timer:IsPastSimMS(400) then --  if 200 milliseconds have elapsed then...
		self:GibThis() -- ...Gib!
	end
end
