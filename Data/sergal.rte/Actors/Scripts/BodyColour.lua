dofile("Base.rte/Constants.lua")
require("AI/NativeHumanAI")

function Create(self)
	self.switched = false
	self.AI = NativeHumanAI:Create(self)
end

function UpdateAI(self)
	self.AI:Update(self)
end

function Update(self)
	if self.switched == false then
		local actor = MovableMan:GetMOFromID(self.RootID)
		if actor and actor.Sharpness ~= 0 then
			if actor.Sharpness == 1 then
				self.switched = true
				self.Frame = 0
			end
			if actor.Sharpness == 2 then
				self.switched = true
				self.Frame = 1
			end
			if actor.Sharpness == 3 then
				self.switched = true
				self.Frame = 2
			end
			if actor.Sharpness == 4 then
				self.switched = true
				self.Frame = 3
			end
			if actor.Sharpness == 5 then
				self.switched = true
				self.Frame = 4
			end
			if actor.Sharpness == 6 then
				self.switched = true
				self.Frame = 5
			end
			if actor.Sharpness == 7 then
				self.switched = true
				self.Frame = 6
			end
			if actor.Sharpness == 8 then
				self.switched = true
				self.Frame = 7
			end
			if actor.Sharpness == 9 then
				self.switched = true
				self.Frame = 8
			end
			if actor.Sharpness == 10 then
				self.switched = true
				self.Frame = 9
			end
			if actor.Sharpness == 11 then
				self.switched = true
				self.Frame = 0
			end
		end
	end
end
