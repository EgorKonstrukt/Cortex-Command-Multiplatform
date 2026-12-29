function Create(self)
	self.switched = false
end

function Update(self)
	if self.switched == false then
		local actor = MovableMan:GetMOFromID(self.RootID)
		if actor and actor.Sharpness ~= 0 and actor.Sharpness < 3 then
			if actor.Sharpness == 2 then
				self.switched = true
				self.Mass = 5
				actor.Sharpness = 1
			else
				self.ToDelete = true
			end
		end
	end
end
