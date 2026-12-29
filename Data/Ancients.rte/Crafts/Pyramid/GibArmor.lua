function Update(self)
	if self:IsAttached() == false then
		self:GibThis()
	end
end
