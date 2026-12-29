function Create(self)
	print("Teleport Activated")
end

function Update(self)
	self.Pos = SceneMan:MovePointToGround(self.Pos, 10, 2)
	self:GibThis()
end
