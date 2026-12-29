function Update(self)
	self.mag = self.Magazine
	if self.mag ~= Nill then
		if self.mag.RoundCount < 1 then
			self:Reload()
		end
	end
end
