-----------------------------------------------------------------------------
--
-----------------------------------------------------------------------------
function CF_ParseLine(s)
	local pos1, pos2

	pos = string.find(s, "=")

	if pos ~= nil then
		local param, value

		s = string.gsub(s, "\n", "")
		s = string.gsub(s, "\r", "")
		param = string.sub(s, 1, pos - 1)
		value = string.sub(s, pos + 1, string.len(s))

		return param, value
	else
		return nil
	end
end
-----------------------------------------------------------------------------
--
-----------------------------------------------------------------------------
function CF_ReadConfigFile(modulename, filename)
	local config = {}

	local f = LuaMan:FileOpen(modulename .. "/" .. filename, "r")
	if f == nil or f < 0 then
		return config
	end

	while not LuaMan:FileEOF(f) do
		line = LuaMan:FileReadLine(f)
		local param, value

		param, value = CF_ParseLine(line)
		if param ~= nil then
			config[param] = value
		end
	end

	LuaMan:FileClose(f)

	return config
end
-----------------------------------------------------------------------------
--
-----------------------------------------------------------------------------
function CF_IsFileExists(modulename, filename)
	return LuaMan:FileExists(modulename .. "/" .. filename)
end
-----------------------------------------------------------------------------
--
-----------------------------------------------------------------------------
