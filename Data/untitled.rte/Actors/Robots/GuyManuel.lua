function Create(self)
	self.blinkTimer = Timer()
	self.parent = nil
	self.Frame = 1
	self.neg = 1

	-- 0		= heart (icon)
	-- 1		= blank
	-- 2-9		= scale
	-- 10		= full
	-- 11-19	= flicker

	actor = MovableMan:GetMOFromID(self.RootID)
	if MovableMan:IsActor(actor) and actor.ID ~= self.ID then
		self.parent = ToActor(actor)
	end
end

function Update(self)
	if self.ID ~= self.RootID then
		actor = MovableMan:GetMOFromID(self.RootID)
		if MovableMan:IsActor(actor) and actor.ID ~= self.ID then
			self.parent = ToActor(actor)
		end
	else
		self.parent = nil

		if self.blinkTimer:IsPastSimMS(40) then
			self.Frame = math.random(11, 19)
			self.blinkTimer:Reset()
		end
	end

	if self.Frame >= 19 then -- topmost light, go down
		self.neg = -1
	end

	if self.Frame <= 11 then -- bottom light, go up
		self.neg = 1
	end

	if self.parent ~= nil then
		if self.parent.Health >= 100 then
			if self.blinkTimer:IsPastSimMS(40) then
				self.Frame = self.Frame + (1 * self.neg)
				self.blinkTimer:Reset()
			end
		else
			if self.parent.Health >= 90 then
				self.Frame = 10
			elseif self.parent.Health >= 90 then
				self.Frame = 9
			elseif self.parent.Health >= 70 then
				self.Frame = 8
			elseif self.parent.Health >= 60 then
				self.Frame = 7
			elseif self.parent.Health >= 50 then
				self.Frame = 6
			elseif self.parent.Health >= 40 then
				self.Frame = 5
			elseif self.parent.Health >= 30 then
				self.Frame = 4
			elseif self.parent.Health >= 20 then
				self.Frame = 3
			elseif self.parent.Health >= 10 then
				self.Frame = 2
			elseif self.parent.Health > 0 then
				if self.blinkTimer:IsPastSimMS(40) then
					self.Frame = math.random(11, 19)
					self.blinkTimer:Reset()
				end
			end
		end
	end

	if self.ToSettle == true then
		self.Frame = 1
	end
end
