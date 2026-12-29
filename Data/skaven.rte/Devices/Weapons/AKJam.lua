function Create(self)
	if self.Magazine ~= nil then
		self.LastAmmo = self.Magazine.RoundCount
	end
end

function Update(self)
	if self:DoneReloading() then
		self.LastAmmo = self.Magazine.RoundCount
	end
	if
		self:IsActivated()
		and self.Magazine ~= nil
		and self.LastAmmo ~= nil
		and self.LastAmmo > self.Magazine.RoundCount
	then
		if math.random() < 0.013 then --Jam
			self.Magazine.RoundCount = 0
		end
		self.LastAmmo = self.Magazine.RoundCount
	end
end
