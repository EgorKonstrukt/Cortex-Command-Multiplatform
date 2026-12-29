function Create(self)
	self.Timer = Timer()
	self.FiringTimer = Timer()
	self.AmmoCounter = 30
	self.Magazine.RoundCount = self.AmmoCounter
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
		self.Timer:IsPastSimMS(50)
		and self.FiringTimer:IsPastSimMS(300)
		and self.AmmoCounter < 30
		and self.AmmoCounter > 20
	then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if
		self.Timer:IsPastSimMS(100)
		and self.FiringTimer:IsPastSimMS(400)
		and self.AmmoCounter < 30
		and self.AmmoCounter > 13
	then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if
		self.Timer:IsPastSimMS(200)
		and self.FiringTimer:IsPastSimMS(450)
		and self.AmmoCounter < 30
		and self.AmmoCounter > 5
	then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if self.Timer:IsPastSimMS(600) and self.FiringTimer:IsPastSimMS(500) and self.AmmoCounter < 30 then
		self.AmmoCounter = self.AmmoCounter + 1
		self.Timer:Reset()
	end

	if self.Magazine ~= nil then
		self.Magazine.RoundCount = self.AmmoCounter
	end
end
