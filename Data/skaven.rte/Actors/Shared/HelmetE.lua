function Create(self)
	self.switched = false
end

function Update(self)
	if self.switched == false then
		local actor = MovableMan:GetMOFromID(self.RootID)
		if actor and actor.Sharpness ~= 0 then
			if actor.Sharpness == 11 or actor.Sharpness == 12 then
				self.switched = true
				self.Mass = 3
				actor.Sharpness = (actor.Sharpness % 2) + 1
			else
				self.ToDelete = true
			end
		end
	end
end
