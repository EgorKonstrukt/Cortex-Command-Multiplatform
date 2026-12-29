function Create(self)
	self.lifeTimer = Timer()
	self.fxTimer = Timer()

	self.life = math.random(22500, 32500)
	self.multiplier = 2 --1.5
	self.limit = 3 -- limit of consequent chems without side effects

	-- get target ID from sharpness

	for actor in MovableMan.Actors do
		if actor.ID == self.Sharpness then
			self.target = ToActor(actor)

			-- strengthen limbs (B31)

			if IsAHuman(actor) then
				self.target = ToAHuman(actor)

				if self.target then
					if self.target.Head then
						self.target.Head.GibWoundLimit = self.target.Head.GibWoundLimit * self.multiplier
						self.target.Head.GibImpulseLimit = self.target.Head.GibImpulseLimit * self.multiplier
						self.target.Head.JointStrength = self.target.Head.JointStrength * self.multiplier
						self.target.Head.DamageMultiplier = self.target.Head.DamageMultiplier / self.multiplier
					end
					if self.target.FGArm then
						self.target.FGArm.GibWoundLimit = self.target.FGArm.GibWoundLimit * self.multiplier
						self.target.FGArm.GibImpulseLimit = self.target.FGArm.GibImpulseLimit * self.multiplier
						self.target.FGArm.JointStrength = self.target.FGArm.JointStrength * self.multiplier
						self.target.FGArm.DamageMultiplier = self.target.FGArm.DamageMultiplier / self.multiplier
					end
					if self.target.BGArm then
						self.target.BGArm.GibWoundLimit = self.target.BGArm.GibWoundLimit * self.multiplier
						self.target.BGArm.GibImpulseLimit = self.target.BGArm.GibImpulseLimit * self.multiplier
						self.target.BGArm.JointStrength = self.target.BGArm.JointStrength * self.multiplier
						self.target.BGArm.DamageMultiplier = self.target.BGArm.DamageMultiplier / self.multiplier
					end
					if self.target.FGLeg then
						self.target.FGLeg.GibWoundLimit = self.target.FGLeg.GibWoundLimit * self.multiplier
						self.target.FGLeg.GibImpulseLimit = self.target.FGLeg.GibImpulseLimit * self.multiplier
						self.target.FGLeg.JointStrength = self.target.FGLeg.JointStrength * self.multiplier
						self.target.FGLeg.DamageMultiplier = self.target.FGLeg.DamageMultiplier / self.multiplier
					end
					if self.target.BGLeg then
						self.target.BGLeg.GibWoundLimit = self.target.BGLeg.GibWoundLimit * self.multiplier
						self.target.BGLeg.GibImpulseLimit = self.target.BGLeg.GibImpulseLimit * self.multiplier
						self.target.BGLeg.JointStrength = self.target.BGLeg.JointStrength * self.multiplier
						self.target.BGLeg.DamageMultiplier = self.target.BGLeg.DamageMultiplier / self.multiplier
					end
				end
			elseif IsACrab(actor) then
				self.target = ToACrab(actor)

				if self.target then
					if self.target.Turret then
						self.target.Turret.GibWoundLimit = self.target.Turret.GibWoundLimit * self.multiplier
						self.target.Turret.GibImpulseLimit = self.target.Turret.GibImpulseLimit * self.multiplier
						self.target.Turret.JointStrength = self.target.Turret.JointStrength * self.multiplier
						self.target.Turret.DamageMultiplier = self.target.Turret.DamageMultiplier / self.multiplier
					end
					if self.target.LeftFGLeg then
						self.target.LeftFGLeg.GibWoundLimit = self.target.LeftFGLeg.GibWoundLimit * self.multiplier
						self.target.LeftFGLeg.GibImpulseLimit = self.target.LeftFGLeg.GibImpulseLimit * self.multiplier
						self.target.LeftFGLeg.JointStrength = self.target.LeftFGLeg.JointStrength * self.multiplier
						self.target.LeftFGLeg.DamageMultiplier = self.target.LeftFGLeg.DamageMultiplier
							/ self.multiplier
					end
					if self.target.RightFGLeg then
						self.target.RightFGLeg.GibWoundLimit = self.target.RightFGLeg.GibWoundLimit * self.multiplier
						self.target.RightFGLeg.GibImpulseLimit = self.target.RightFGLeg.GibImpulseLimit
							* self.multiplier
						self.target.RightFGLeg.JointStrength = self.target.RightFGLeg.JointStrength * self.multiplier
						self.target.RightFGLeg.DamageMultiplier = self.target.RightFGLeg.DamageMultiplier
							/ self.multiplier
					end
					if self.target.LeftBGLeg then
						self.target.LeftBGLeg.GibWoundLimit = self.target.LeftBGLeg.GibWoundLimit * self.multiplier
						self.target.LeftBGLeg.GibImpulseLimit = self.target.LeftBGLeg.GibImpulseLimit * self.multiplier
						self.target.LeftBGLeg.JointStrength = self.target.LeftBGLeg.JointStrength * self.multiplier
						self.target.LeftBGLeg.DamageMultiplier = self.target.LeftBGLeg.DamageMultiplier
							/ self.multiplier
					end
					if self.target.RightBGLeg then
						self.target.RightBGLeg.GibWoundLimit = self.target.RightBGLeg.GibWoundLimit * self.multiplier
						self.target.RightBGLeg.GibImpulseLimit = self.target.RightBGLeg.GibImpulseLimit
							* self.multiplier
						self.target.RightBGLeg.JointStrength = self.target.RightBGLeg.JointStrength * self.multiplier
						self.target.RightBGLeg.DamageMultiplier = self.target.RightBGLeg.DamageMultiplier
							/ self.multiplier
					end
				end
			end

			self.Pos = self.target.Pos

			self.target.GibWoundLimit = self.target.GibWoundLimit * self.multiplier
			self.target.GibImpulseLimit = self.target.GibImpulseLimit * self.multiplier
			--self.target.DamageMultiplier = self.target.DamageMultiplier / self.multiplier;	-- doesn't work

			self.target:SetNumberValue("Chem Buff", self.target:GetNumberValue("Chem Buff") + 1)

			if self.target:GetNumberValue("Chem Buff") > self.limit then
				self.target.Health = self.target.Health - 10
			end
		end
	end
end

function Update(self)
	-- removed rapid regen and replaced with damage multiplier decrease

	if self.target and MovableMan:IsActor(self.target) and not self.target:IsDead() then -- must have target, otherwise delete
		for i = 1, MovableMan:GetMOIDCount() - 1 do
			local mo = MovableMan:GetMOFromID(i)
			if mo ~= nil then
				if mo.RootID == self.target.ID then
					if math.random() <= 0.3 - (self.lifeTimer.ElapsedSimTimeMS / 200000) then
						fx1 = CreateMOPixel("Chem Glow A " .. math.random(3), "Untitled.rte")
						fx1.Pos = mo.Pos + Vector(math.random(), 0):RadRotate(2 * math.pi * math.random())
						fx1.Vel = mo.Vel * math.random()
						MovableMan:AddParticle(fx1)
					end
				end
			end
		end

		if self.lifeTimer:IsPastSimMS(self.life) then
			if IsAHuman(self.target) then
				if self.target.Head then
					self.target.Head.GibWoundLimit = self.target.Head.GibWoundLimit / self.multiplier
					self.target.Head.GibImpulseLimit = self.target.Head.GibImpulseLimit / self.multiplier
					self.target.Head.JointStrength = self.target.Head.JointStrength / self.multiplier
					self.target.Head.DamageMultiplier = self.target.Head.DamageMultiplier * self.multiplier
				end
				if self.target.FGArm then
					self.target.FGArm.GibWoundLimit = self.target.FGArm.GibWoundLimit / self.multiplier
					self.target.FGArm.GibImpulseLimit = self.target.FGArm.GibImpulseLimit / self.multiplier
					self.target.FGArm.JointStrength = self.target.FGArm.JointStrength / self.multiplier
					self.target.FGArm.DamageMultiplier = self.target.FGArm.DamageMultiplier * self.multiplier
				end
				if self.target.BGArm then
					self.target.BGArm.GibWoundLimit = self.target.BGArm.GibWoundLimit / self.multiplier
					self.target.BGArm.GibImpulseLimit = self.target.BGArm.GibImpulseLimit / self.multiplier
					self.target.BGArm.JointStrength = self.target.BGArm.JointStrength / self.multiplier
					self.target.BGArm.DamageMultiplier = self.target.BGArm.DamageMultiplier * self.multiplier
				end
				if self.target.FGLeg then
					self.target.FGLeg.GibWoundLimit = self.target.FGLeg.GibWoundLimit / self.multiplier
					self.target.FGLeg.GibImpulseLimit = self.target.FGLeg.GibImpulseLimit / self.multiplier
					self.target.FGLeg.JointStrength = self.target.FGLeg.JointStrength / self.multiplier
					self.target.FGLeg.DamageMultiplier = self.target.FGLeg.DamageMultiplier * self.multiplier
				end
				if self.target.BGLeg then
					self.target.BGLeg.GibWoundLimit = self.target.BGLeg.GibWoundLimit / self.multiplier
					self.target.BGLeg.GibImpulseLimit = self.target.BGLeg.GibImpulseLimit / self.multiplier
					self.target.BGLeg.JointStrength = self.target.BGLeg.JointStrength / self.multiplier
					self.target.BGLeg.DamageMultiplier = self.target.BGLeg.DamageMultiplier * self.multiplier
				end
			elseif IsACrab(self.target) then
				if self.target.Turret then
					self.target.Turret.GibWoundLimit = self.target.Turret.GibWoundLimit / self.multiplier
					self.target.Turret.GibImpulseLimit = self.target.Turret.GibImpulseLimit / self.multiplier
					self.target.Turret.JointStrength = self.target.Turret.JointStrength / self.multiplier
					self.target.Turret.DamageMultiplier = self.target.Turret.DamageMultiplier * self.multiplier
				end
				if self.target.LeftFGLeg then
					self.target.LeftFGLeg.GibWoundLimit = self.target.LeftFGLeg.GibWoundLimit / self.multiplier
					self.target.LeftFGLeg.GibImpulseLimit = self.target.LeftFGLeg.GibImpulseLimit / self.multiplier
					self.target.LeftFGLeg.JointStrength = self.target.LeftFGLeg.JointStrength / self.multiplier
					self.target.LeftFGLeg.DamageMultiplier = self.target.LeftFGLeg.DamageMultiplier * self.multiplier
				end
				if self.target.RightFGLeg then
					self.target.RightFGLeg.GibWoundLimit = self.target.RightFGLeg.GibWoundLimit / self.multiplier
					self.target.RightFGLeg.GibImpulseLimit = self.target.RightFGLeg.GibImpulseLimit / self.multiplier
					self.target.RightFGLeg.JointStrength = self.target.RightFGLeg.JointStrength / self.multiplier
					self.target.RightFGLeg.DamageMultiplier = self.target.RightFGLeg.DamageMultiplier * self.multiplier
				end
				if self.target.LeftBGLeg then
					self.target.LeftBGLeg.GibWoundLimit = self.target.LeftBGLeg.GibWoundLimit / self.multiplier
					self.target.LeftBGLeg.GibImpulseLimit = self.target.LeftBGLeg.GibImpulseLimit / self.multiplier
					self.target.LeftBGLeg.JointStrength = self.target.LeftBGLeg.JointStrength / self.multiplier
					self.target.LeftBGLeg.DamageMultiplier = self.target.LeftBGLeg.DamageMultiplier * self.multiplier
				end
				if self.target.RightBGLeg then
					self.target.RightBGLeg.GibWoundLimit = self.target.RightBGLeg.GibWoundLimit / self.multiplier
					self.target.RightBGLeg.GibImpulseLimit = self.target.RightBGLeg.GibImpulseLimit / self.multiplier
					self.target.RightBGLeg.JointStrength = self.target.RightBGLeg.JointStrength / self.multiplier
					self.target.RightBGLeg.DamageMultiplier = self.target.RightBGLeg.DamageMultiplier * self.multiplier
				end
			end

			self.target.GibWoundLimit = self.target.GibWoundLimit / self.multiplier
			self.target.GibImpulseLimit = self.target.GibImpulseLimit / self.multiplier
			self.target:SetNumberValue("Chem Buff", self.target:GetNumberValue("Chem Buff") - 1)

			self.ToDelete = true
		end

		--print(0.3-self.lifeTimer.ElapsedSimTimeMS/200000);
	else
		self.ToDelete = true
	end
end

function Destroy(self)
	--[[
	if self.target then

		if IsAHuman(self.target) then

			if self.target.Head then
				self.target.Head.GibWoundLimit = self.target.Head.GibWoundLimit / self.multiplier;
				self.target.Head.GibImpulseLimit = self.target.Head.GibImpulseLimit / self.multiplier;
				self.target.Head.JointStrength = self.target.Head.JointStrength / self.multiplier;
				self.target.Head.DamageMultiplier = self.target.Head.DamageMultiplier * self.multiplier;
			end
			if self.target.FGArm then
				self.target.FGArm.GibWoundLimit = self.target.FGArm.GibWoundLimit / self.multiplier;
				self.target.FGArm.GibImpulseLimit = self.target.FGArm.GibImpulseLimit / self.multiplier;
				self.target.FGArm.JointStrength = self.target.FGArm.JointStrength / self.multiplier;
				self.target.FGArm.DamageMultiplier = self.target.FGArm.DamageMultiplier * self.multiplier;
			end
			if self.target.BGArm then
				self.target.BGArm.GibWoundLimit = self.target.BGArm.GibWoundLimit / self.multiplier;
				self.target.BGArm.GibImpulseLimit = self.target.BGArm.GibImpulseLimit / self.multiplier;
				self.target.BGArm.JointStrength = self.target.BGArm.JointStrength / self.multiplier;
				self.target.BGArm.DamageMultiplier = self.target.BGArm.DamageMultiplier * self.multiplier;
			end
			if self.target.FGLeg then
				self.target.FGLeg.GibWoundLimit = self.target.FGLeg.GibWoundLimit / self.multiplier;
				self.target.FGLeg.GibImpulseLimit = self.target.FGLeg.GibImpulseLimit / self.multiplier;
				self.target.FGLeg.JointStrength = self.target.FGLeg.JointStrength / self.multiplier;
				self.target.FGLeg.DamageMultiplier = self.target.FGLeg.DamageMultiplier * self.multiplier;
			end
			if self.target.BGLeg then
				self.target.BGLeg.GibWoundLimit = self.target.BGLeg.GibWoundLimit / self.multiplier;
				self.target.BGLeg.GibImpulseLimit = self.target.BGLeg.GibImpulseLimit / self.multiplier;
				self.target.BGLeg.JointStrength = self.target.BGLeg.JointStrength / self.multiplier;
				self.target.BGLeg.DamageMultiplier = self.target.BGLeg.DamageMultiplier * self.multiplier;
			end
			
		elseif IsACrab(self.target) then

			if self.target.Turret then
				self.target.Turret.GibWoundLimit = self.target.Turret.GibWoundLimit / self.multiplier;
				self.target.Turret.GibImpulseLimit = self.target.Turret.GibImpulseLimit / self.multiplier;
				self.target.Turret.JointStrength = self.target.Turret.JointStrength / self.multiplier;
				self.target.Turret.DamageMultiplier = self.target.Turret.DamageMultiplier * self.multiplier;
			end
			if self.target.LeftFGLeg then
				self.target.LeftFGLeg.GibWoundLimit = self.target.LeftFGLeg.GibWoundLimit / self.multiplier;
				self.target.LeftFGLeg.GibImpulseLimit = self.target.LeftFGLeg.GibImpulseLimit / self.multiplier;
				self.target.LeftFGLeg.JointStrength = self.target.LeftFGLeg.JointStrength / self.multiplier;
				self.target.LeftFGLeg.DamageMultiplier = self.target.LeftFGLeg.DamageMultiplier * self.multiplier;
			end
			if self.target.RightFGLeg then
				self.target.RightFGLeg.GibWoundLimit = self.target.RightFGLeg.GibWoundLimit / self.multiplier;
				self.target.RightFGLeg.GibImpulseLimit = self.target.RightFGLeg.GibImpulseLimit / self.multiplier;
				self.target.RightFGLeg.JointStrength = self.target.RightFGLeg.JointStrength / self.multiplier;
				self.target.RightFGLeg.DamageMultiplier = self.target.RightFGLeg.DamageMultiplier * self.multiplier;
			end
			if self.target.LeftBGLeg then
				self.target.LeftBGLeg.GibWoundLimit = self.target.LeftBGLeg.GibWoundLimit / self.multiplier;
				self.target.LeftBGLeg.GibImpulseLimit = self.target.LeftBGLeg.GibImpulseLimit / self.multiplier;
				self.target.LeftBGLeg.JointStrength = self.target.LeftBGLeg.JointStrength / self.multiplier;
				self.target.LeftBGLeg.DamageMultiplier = self.target.LeftBGLeg.DamageMultiplier * self.multiplier;
			end
				if self.target.RightBGLeg then
				self.target.RightBGLeg.GibWoundLimit = self.target.RightBGLeg.GibWoundLimit / self.multiplier;
				self.target.RightBGLeg.GibImpulseLimit = self.target.RightBGLeg.GibImpulseLimit / self.multiplier;
				self.target.RightBGLeg.JointStrength = self.target.RightBGLeg.JointStrength / self.multiplier;
				self.target.RightBGLeg.DamageMultiplier = self.target.RightBGLeg.DamageMultiplier * self.multiplier;
			end
		end

		self.target.GibWoundLimit = self.target.GibWoundLimit / self.multiplier;
		self.target.GibImpulseLimit = self.target.GibImpulseLimit / self.multiplier;
		--self.target.DamageMultiplier = self.target.DamageMultiplier * self.multiplier;

		self.target:SetNumberValue("Chem Buff", self.target:GetNumberValue("Chem Buff")-1);
	end
]]
	--
end
