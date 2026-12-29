-- chance to spawn without mask/helmet?

function Create(self)
	if math.random() <= 0.20 then -- 20% chance
		self.ToDelete = true
	else
		self.Frame = math.floor(math.random() * 3)
	end
end
