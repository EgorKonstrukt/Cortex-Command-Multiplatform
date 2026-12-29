function Update(self)
	local actor = MovableMan:GetMOFromID(self.RootID)
	if actor and actor.Sharpness == 0 then
		actor.Sharpness = math.random(9, 12)
		self.ToDelete = true
	end
end
