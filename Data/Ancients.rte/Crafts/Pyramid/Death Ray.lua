function DeathRay(self)
	for particle in MovableMan.Particles do
		local dist = SceneMan:ShortestDistance(self.Pos, particle.Pos, true)
		if dist.Magnitude < 100 then
			if particle.PresetName == "Pyramid Bomb" then
				self.bomb = particle
				self.bomb:GibThis()
			end
		end
	end
end
