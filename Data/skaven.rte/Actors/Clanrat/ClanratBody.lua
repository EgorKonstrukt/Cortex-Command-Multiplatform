function Update(self)
	local actor = MovableMan:GetMOFromID(self.RootID)
	if actor and actor.Sharpness == 0 then
		local rand = math.random(0, 100)
		if rand < 30 then
			actor.Sharpness = math.floor(math.random(1, 2.99))
		elseif rand < 80 then
			actor.Sharpness = math.floor(math.random(3, 8.99))
		else
			actor.Sharpness = math.floor(math.random(9, 11.99))
		end
		self.ToDelete = true
	end
end
