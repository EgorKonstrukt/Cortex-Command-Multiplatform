-- chance to spawn without mask/helmet?

function Create(self)
	if math.random() <= 0.10 then -- 10% chance
		self.ToDelete = true
	else
		self.Frame = math.floor(math.random() * 4)
	end
end

--heavy merc has a 2% chance of spawning without any headgear
