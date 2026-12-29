dofile("Base.rte/Constants.lua")
require("AI/NativeCrabAI") --dofile("Base.rte/AI/NativeCrabAI.lua")

function Create(self)
	self.AI = NativeCrabAI:Create(self)
end

function UpdateAI(self)
	self.AI:Update(self)
end

function Update(self)
	if self:GetController():IsState(Controller.BODY_CROUCH) then
		if self:GetController():IsState(Controller.BODY_JUMP) then
			if math.abs(self.AngularVel) < 1000 / (self.Radius + 1) then
				if self.HFlipped == true then
					self.AngularVel = self.AngularVel + 3
				else
					self.AngularVel = self.AngularVel - 3
				end
			end

			local part = CreateMOSParticle("Longsmoke " .. math.random(2))
			part.Pos = self.Pos
			part.Vel = (self.Vel * math.random())
				+ Vector(math.random() * (math.abs(self.AngularVel) / 4), 0):RadRotate(2 * math.pi * math.random())
			MovableMan:AddParticle(part)

			if self.Vel.Largest > 20 then
				local part2 = CreateMOSParticle("Longsmoke " .. math.random(2) + 1)
				part2.Pos = self.Pos
				part2.Vel = (self.Vel * RangeRand(0.5, 1.0))
					+ Vector(math.random() * (math.abs(self.AngularVel) / 6), 0):RadRotate(2 * math.pi * math.random())
				MovableMan:AddParticle(part2)
			end
		else
			self.AngularVel = self.AngularVel * 0.9 -- brakes
		end
	end
end
