function Create(self)
	--self.addedGrenade = false;
	self.blinkTimer = Timer()
	self.blinkTime = 1000
end

function Update(self)
	--[[
	if self.RootID ~= self.ID then
		local actor = MovableMan:GetMOFromID(self.RootID);
		if MovableMan:IsActor(actor) then
			self.parent = ToActor(actor);
		end
	else
		if self.addedGrenade == false and self:IsActivated() and MovableMan:IsActor(self.parent) then
			self.addedGrenade = true;
			local bomb = self.parent:AddInventoryItem(CreateTDExplosive(self.PresetName, "untitled.rte"));
			if self.parent:IsInventoryEmpty() == false then
				self.parent:GetController():SetState(Controller.WEAPON_CHANGE_PREV,false);
			end
		end
	end
]]
	--
	if self.Fuze then
		if self.Fuze:IsPastSimMS(4000) then
			self:GibThis()
		else
			if self.blinkTimer:IsPastSimMS(self.blinkTime) then
				self.blinkTimer:Reset()
				self.blinkTime = self.blinkTime * 0.75

				sfx = CreateAEmitter("Timer Beep", "untitled.rte")
				sfx.Pos = self.Pos
				MovableMan:AddParticle(sfx)

				gfx = CreateMOPixel("Laser Pointer Dot Red B " .. math.random(3), "untitled.rte")
				gfx.Pos = self.Pos
				MovableMan:AddParticle(gfx)
			end
		end
	elseif self:IsActivated() then
		self.Fuze = Timer()
		self.blinkTimer:Reset()
	end
end

function Destroy(self)
	if self.Fuze then
		local Payload = CreateMOSRotating("Plasma Grenade Payload", "untitled.rte")
		if Payload then
			Payload.Pos = self.Pos
			MovableMan:AddParticle(Payload)
			Payload:GibThis()
		end
	end
end
