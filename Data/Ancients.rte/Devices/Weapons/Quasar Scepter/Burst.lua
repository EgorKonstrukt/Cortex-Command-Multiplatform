function Create(self)
	self.rechtime = self.ReloadTime
	self.roundfull = self.Magazine.RoundCount
end

function Update(self)
	if self.Magazine ~= nil then
		self.rechfac = 1 / (1 - (self.Magazine.RoundCount / self.roundfull))
		self.BaseReloadTime = self.rechtime / self.rechfac
		if self:IsFull() == false and self:IsActivated() == false and self.Magazine.RoundCount ~= 0 then
			self:Reload()
		end
	end
end
