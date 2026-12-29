function Create(self)
	self.Timer = Timer()
	self.FiringTimer = Timer()
	self.AmmoCounter = 100
	self.Magazine.RoundCount = self.AmmoCounter
end

function Update(self)
	if self.AmmoCounter < 5 then
		actor = MovableMan:GetMOFromID(self.RootID)
		if MovableMan:IsActor(actor) then
			self.parent = ToActor(actor)
		end
		self.parent:GetController():SetState(Controller.WEAPON_FIRE, false)
	end

	if self:IsActivated() and self.FiringTimer:IsPastSimMS(50) and self.AmmoCounter > 5 then
		self.AmmoCounter = self.AmmoCounter - 5
		self.FiringTimer:Reset()
		self.Timer:Reset()
	end

	if self.AmmoCounter > 100 then
		self.AmmoCounter = 100
		self.Timer:Reset()
	end

	if self.Timer:IsPastSimMS(250) and self.AmmoCounter < 100 and self.AmmoCounter > 50 then
		self.AmmoCounter = self.AmmoCounter + 10
		self.Timer:Reset()
	end

	if self.Timer:IsPastSimMS(250) and self.AmmoCounter < 100 and self.AmmoCounter > 25 then
		self.AmmoCounter = self.AmmoCounter + 5
		self.Timer:Reset()
	end

	if self.Timer:IsPastSimMS(250) and self.AmmoCounter < 100 and self.AmmoCounter > 10 then
		self.AmmoCounter = self.AmmoCounter + 3
		self.Timer:Reset()
	end

	if self.Timer:IsPastSimMS(250) and self.AmmoCounter < 100 then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if self.Magazine ~= nil then
		self.Magazine.RoundCount = self.AmmoCounter
	end
end
