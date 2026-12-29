function Create(self)
	self.minframe = 0
	self.maxframe = 0
	self.growthframe = 0
	self.counter = 0
	self.lifetimer = Timer()

	local chance = math.random(1, 8)
	if chance == 1 then
		self.minframe = 1
		self.maxframe = 6
		self.growthframe = 3
	elseif chance == 2 then
		self.minframe = 7
		self.maxframe = 12
		self.growthframe = 9
	elseif chance == 3 then
		self.minframe = 13
		self.maxframe = 18
		self.growthframe = 15
	elseif chance == 4 then
		self.minframe = 19
		self.maxframe = 23
		self.growthframe = 21
	elseif chance == 5 then
		self.minframe = 24
		self.maxframe = 29
		self.growthframe = 26
	elseif chance == 6 then
		self.minframe = 30
		self.maxframe = 35
		self.growthframe = 32
	elseif chance == 7 then
		self.minframe = 36
		self.maxframe = 41
		self.growthframe = 38
	elseif chance == 8 then
		self.minframe = 42
		self.maxframe = 47
		self.growthframe = 44
	end
end

function Update(self)
	self.ToSettle = false
	if self.lifetimer:IsPastSimMS(550) == true then
		self.lifetimer:Reset()
		if self.minframe < self.maxframe then
			self.minframe = self.minframe + 1
		elseif self.minframe == self.maxframe then
			if self:GetAltitude(0, 4) < 2 then
				self.ToSettle = true
			end
		end
	end
	self.Frame = self.minframe

	if self.minframe == self.growthframe and self.counter == 0 then
		local vec = Vector(0, -3)
		if self.Mass == 1 then
			vec.X = -5
		else
			vec.X = 5
		end
		local hit = SceneMan:CastStrengthRay(self.Pos + Vector(0, -5), vec, 81, Vector(), 0, 144, true)

		if hit == false then
			local grass = CreateMOPixel("Grass Seed B", "Xenobiology.rte")
			grass.Pos = self.Pos + vec
			grass.Mass = self.Mass
			MovableMan:AddParticle(grass)
		end

		self.counter = 1
	end
end
