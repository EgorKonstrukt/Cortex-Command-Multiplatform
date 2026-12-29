function Create(self)
	self.GibTimer = Timer()

	if math.random() > 0.5 then
		self.AngularVel = -math.random(5, 8)
	else
		self.AngularVel = math.random(5, 8)
	end
end

function Update(self)
	if self.GibTimer:IsPastSimMS(1000) then
		self:GibThis()
	elseif self.Vel.Largest > 5 then
		self.GibTimer:Reset()
	end
end

function Destroy(self)
	ActivityMan:GetActivity():ReportDeath(self.Team, -1)
end
