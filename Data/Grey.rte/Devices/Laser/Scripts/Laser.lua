function Create(self)
	self.fireTimer = Timer()
	self.rechargeTimer = Timer()
	self.negatore = 1
	self.fired = false
	self.ammoCounter = 120
	self.charge = 0

	self.damageParNum = 2

	self.fireDelay = 25
	self.rechargeDelay = 50

	self.beamLength = 500
	self.beamSpacing = 5

	self.beamAmount = math.ceil(self.beamLength / self.beamSpacing)

	self.beamEffectSpacing = 12

	self.Magazine.RoundCount = self.ammoCounter
end

function Update(self)
	if self.HFlipped == false then
		self.negatore = 1
	else
		self.negatore = -1
	end

	if MovableMan:IsParticle(self.beamSound) then
		self.beamSound.ToDelete = false
		self.beamSound.ToSettle = false
		self.beamSound.PinStrength = 1000
		self.beamSound.Pos = self.MuzzlePos
		if self:IsActivated() and self.ammoCounter > 1 then
			self.beamSound:EnableEmission(true)
		else
			self.beamSound:EnableEmission(false)
		end
	else
		self.beamSound = CreateAEmitter("Plasma Lance Sound Beam")
		self.beamSound.Pos = self.MuzzlePos
		MovableMan:AddParticle(self.beamSound)
	end

	if self:IsActivated() then
		if self.charge > 60 then
			if self.ammoCounter > 1 then
				if self.fired == false then
					local soundfx = CreateAEmitter("Plasma Lance Sound Burst")
					soundfx.Pos = self.MuzzlePos
					MovableMan:AddParticle(soundfx)
				end

				if self.fireTimer:IsPastSimMS(self.fireDelay) then
					self.fireTimer:Reset()

					self.ammoCounter = self.ammoCounter - 1

					local effectPar = CreateMOPixel("Plasma Lance Effect Particle " .. math.ceil(math.random() * 4))
					effectPar.Pos = self.MuzzlePos
					effectPar:SetWhichMOToNotHit(MovableMan:GetMOFromID(self.RootID), -1)
					if MovableMan:IsActor(actor) then
						effectPar.Team = ToActor(actor).Team
						effectPar.IgnoresTeamHits = true
					end
					MovableMan:AddParticle(effectPar)

					local rayHit = false
					local laserPointVectorA = self.MuzzlePos
					local laserPointVectorB = self.MuzzlePos
					local rayLengthA = 0
					local rayLengthB = 0

					for i = 1, self.beamAmount do
						rayLengthB = rayLengthA
						rayLengthA = (i / self.beamAmount) * self.beamLength
						local checkPos = self.MuzzlePos + Vector(rayLengthA * self.negatore, 0):RadRotate(self.RotAngle)
						if SceneMan.SceneWrapsX == true then
							if checkPos.X > SceneMan.SceneWidth then
								checkPos = Vector(checkPos.X - SceneMan.SceneWidth, checkPos.Y)
							elseif checkPos.X < 0 then
								checkPos = Vector(SceneMan.SceneWidth + checkPos.X, checkPos.Y)
							end
						end
						laserPointVectorB = laserPointVectorA
						laserPointVectorA = checkPos
						if SceneMan:GetTerrMatter(checkPos.X, checkPos.Y) ~= 0 then
							rayHit = true
							break
						else
							local checkMOPix = SceneMan:GetMOIDPixel(checkPos.X, checkPos.Y)
							if checkMOPix ~= 255 and checkMOPix ~= self.RootID then
								rayHit = true
								break
							end
						end
					end

					local beamEffectAmount = math.ceil(rayLengthB / self.beamEffectSpacing)

					for i = 1, beamEffectAmount do
						local effectPar = CreateMOPixel(
							"Particle Plasma Lance Beam Effect "
								.. math.ceil((((i / beamEffectAmount) * rayLengthB) / self.beamLength) * 10)
						)
						local hitPos = self.MuzzlePos
							+ Vector((i / beamEffectAmount) * rayLengthB * self.negatore, 0):RadRotate(self.RotAngle)
						if SceneMan.SceneWrapsX == true then
							if hitPos.X > SceneMan.SceneWidth then
								hitPos = Vector(hitPos.X - SceneMan.SceneWidth, hitPos.Y)
							elseif hitPos.X < 0 then
								hitPos = Vector(SceneMan.SceneWidth + hitPos.X, hitPos.Y)
							end
						end
						effectPar.Pos = hitPos
						effectPar:SetWhichMOToNotHit(MovableMan:GetMOFromID(self.RootID), -1)
						if MovableMan:IsActor(actor) then
							effectPar.Team = ToActor(actor).Team
							effectPar.IgnoresTeamHits = true
						end
						MovableMan:AddParticle(effectPar)
					end

					if rayHit == true then
						for i = 1, self.damageParNum do
							local damagePar = CreateMOPixel("Particle Plasma Lance Damage")
							damagePar.Pos = laserPointVectorB
							damagePar.Vel = Vector(200, 0):RadRotate(math.random() * (math.pi * 2))
							damagePar:SetWhichMOToNotHit(MovableMan:GetMOFromID(self.RootID), -1)

							if MovableMan:IsActor(actor) then
								damagePar.Team = ToActor(actor).Team
								damagePar.IgnoresTeamHits = true
							end

							MovableMan:AddParticle(damagePar)
						end

						-- for i = 1, #self.particleTable do
						-- 	if MovableMan:IsParticle(self.particleTable[i]) then
						-- 		self.particleTable[i].ToDelete = true
						-- 	end
						-- end
						local effectPar = CreateMOPixel("Particle Plasma Lance Splash Effect")
						effectPar.Pos = laserPointVectorB
						if MovableMan:IsActor(actor) then
							effectPar.Team = ToActor(actor).Team
							effectPar.IgnoresTeamHits = true
						end
						MovableMan:AddParticle(effectPar)
					end
				end
			else
				if MovableMan:IsParticle(self.beamSound) then
					self.beamSound.ToDelete = true
				end
			end
			self.fired = true
		else
			self.charge = self.charge + 1
		end
	else
		if self.fired == true then
			self.rechargeTimer:Reset()
			self.fired = false
		end
		if self.charge > 0 then
			self.charge = self.charge - 1
		end
		if self.rechargeTimer:IsPastSimMS(self.rechargeDelay) and self.ammoCounter < 120 then
			self.rechargeTimer:Reset()
			self.ammoCounter = self.ammoCounter + 1
		end
	end

	if self.Magazine ~= nil then
		self.Magazine.RoundCount = self.ammoCounter
	end
end

function Destroy(self)
	if MovableMan:IsParticle(self.beamSound) then
		self.beamSound.ToDelete = true
	end
end
