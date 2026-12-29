function Create(self)
	self.checkdistance = 500
	self.checktimer = Timer()
	self.timertwo = Timer()
	self.checkfor = "Shooter Plant"
	self.count = 0
	self.countto = 2
end

function Update(self)
	if self.checktimer:IsPastSimMS(3000) == true then
		self.checktimer:Reset()
		for actor in MovableMan.Actors do
			if actor.ClassName == "ACrab" then
				if actor.PresetName == self.checkfor then
					local dist = SceneMan:ShortestDistance(actor.Pos, self.Pos, true)
					if dist.Magnitude < self.checkdistance then
						self.count = self.count + 1
					end
				end
			end
		end
	end
	if self.timertwo:IsPastSimMS(3000) == true then
		self.timertwo:Reset()
		if self.count < self.countto and self:GetAltitude(0, 0) < 10 then
			self:GibThis()
			local acrocket = CreateMOSRotating("Plant Poof", "Xenobiology.rte")
			acrocket.Pos = self.Pos
			acrocket.Vel = Vector(0, 0)
			acrocket.RotAngle = 0
			MovableMan:AddParticle(acrocket)
		else
			self.count = 0
		end
	end
end
