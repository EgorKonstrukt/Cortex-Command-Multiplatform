function Create(self)
	self.Timer = Timer()
	self.FiringTimer = Timer()
	self.AmmoCounter = 20

	if self.Magazine ~= nil then
		self.Magazine.RoundCount = self.AmmoCounter
	end
end

function Update(self)
	if self.AmmoCounter < 2 then
		actor = MovableMan:GetMOFromID(self.RootID)
		if MovableMan:IsActor(actor) then
			self.parent = ToActor(actor)
		end
		self.parent:GetController():SetState(Controller.WEAPON_FIRE, false)
	end

	if self:IsActivated() and self.FiringTimer:IsPastSimMS(100) and self.AmmoCounter > 1 then
		self.AmmoCounter = self.AmmoCounter - 1
		self.FiringTimer:Reset()
		self.Timer:Reset()
	end

	if
		self.Timer:IsPastSimMS(40)
		and self.FiringTimer:IsPastSimMS(250)
		and self.AmmoCounter < 20
		and self.AmmoCounter > 12
	then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if
		self.Timer:IsPastSimMS(90)
		and self.FiringTimer:IsPastSimMS(300)
		and self.AmmoCounter < 20
		and self.AmmoCounter > 8
	then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if
		self.Timer:IsPastSimMS(180)
		and self.FiringTimer:IsPastSimMS(350)
		and self.AmmoCounter < 20
		and self.AmmoCounter > 4
	then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if self.Timer:IsPastSimMS(500) and self.FiringTimer:IsPastSimMS(400) and self.AmmoCounter < 20 then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if self.Magazine ~= nil then
		self.Magazine.RoundCount = self.AmmoCounter
	end
end
