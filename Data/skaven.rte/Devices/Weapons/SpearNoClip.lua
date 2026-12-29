function Update(self)
	if self.RootID == self.ID then
		self.GetsHitByMOs = true
	else
		self.GetsHitByMOs = false
	end
end
