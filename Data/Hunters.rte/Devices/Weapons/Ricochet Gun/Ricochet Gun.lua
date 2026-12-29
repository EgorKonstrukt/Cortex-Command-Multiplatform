function Create(self)
	self.primeiro = true
	self.recarrega = self.ReloadTime
	self.BaseReloadTime = 100
	-- if ActivityMan:TeamIsCPU(MovableMan:GetMOFromID(self.RootID).Team) then
	if math.random() < 0.5 then
		self:SetNextMagazineName("Ricochet Gun Mag Bounce")
	else
		self:SetNextMagazineName("Ricochet Gun Mag Sharp")
	end
	-- end
	self:Reload()
end

function Update(self)
	if self.primeiro == true and self:DoneReloading() then
		self.BaseReloadTime = self.recarrega
		self.primeiro = false
	end
end
