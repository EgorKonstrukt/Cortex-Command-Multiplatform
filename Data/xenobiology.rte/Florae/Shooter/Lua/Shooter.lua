function Create(self)
	--self.animTimer = Timer()

	--self.frameChangeTime = 100 -- This is the time interval between changing frames (In miliseconds).

	--self.maxFrame = 12 -- This is the frame at which you want the animation to stop at.
	self.PopScale = 1.2
end

function Update(self)
	--if self.Frame >= self.maxFrame then
	---	self.Frame = self.maxFrame
	--else
	--	if self.animTimer:IsPastSimMS(self.frameChangeTime) then
	--		self.Frame = self.Frame + 1
	--		self.animTimer:Reset()
	--	end
	--end
	if self.Frame >= 13 then
		self.ToDelete = true
		local shooterplant = CreateACrab("Shooter Plant", "Xenobiology.rte")
		shooterplant.Pos = self.Pos
		shooterplant.Vel = Vector(0, 0)
		shooterplant.RotAngle = 0
		--local act = ActivityMan:GetActivity()
		--ToGameActivity(act):AddObjectivePoint("ALERT", shooterplant.Pos+Vector(0,-160), Activity.TEAM_1, GameActivity.ARROWDOWN);
		MovableMan:AddActor(shooterplant)

		--ToGameActivity(ActivityMan:GetActivity()):ClearObjectivePoints()
	end
end
