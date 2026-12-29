function Create(self)
	self.cooldownTimer = Timer()
	self.bulletTimer = Timer()
	self.cooldownCounter = self.Magazine.RoundCount
	self.roundCost = 25
	self.maxAmmo = 100
	self.Magazine.RoundCount = self.maxAmmo
	self.resetAmmo = false
end

function Update(self)
	if self.Magazine ~= Nill then
		if self.resetAmmo == true then
			self.Magazine.RoundCount = self.maxAmmo
			self.resetAmmo = false
		end
		if self.cooldownTimer:IsPastSimMS(30) and self.Magazine.RoundCount < self.maxAmmo then
			self.cooldownCounter = self.Magazine.RoundCount
			self.Magazine.RoundCount = self.cooldownCounter + 1
			self.cooldownTimer:Reset()
		end
		if self.bulletTimer:IsPastSimMS(250) and self:IsActivated() == true then
			self.cooldownCounter = self.Magazine.RoundCount
			self.Magazine.RoundCount = self.cooldownCounter - self.roundCost
			self.bulletTimer:Reset()
			self.cooldownTimer:Reset()
		end
		if self.Magazine.RoundCount < 1 then
			self.Magazine:GibThis()
			self:Reload()
			self.resetAmmo = true
		end
	end
end
