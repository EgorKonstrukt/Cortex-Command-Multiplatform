function Create(self)
	self.RateOfFire = 4 * self.RateOfFire / 3
	self.fired = false
	self.fireTimer = Timer()
end

function Update(self)
	local delay = 30000 / (3 * self.RateOfFire / 4)

	if self.fired == true then
		if self.fireTimer:IsPastSimMS(delay) then
			self:Activate()
			self.fired = false
		else
			self:Deactivate()
		end
	elseif self:IsActivated() then
		if self.triggerPulled == false then
			self:Deactivate()
			self.fired = true
			self.triggerPulled = true
			self.fireTimer:Reset()
		end
	else
		self.triggerPulled = false
	end

	if self.Magazine and self.Magazine.RoundCount == 0 then
		self:Reload()
	end
end
