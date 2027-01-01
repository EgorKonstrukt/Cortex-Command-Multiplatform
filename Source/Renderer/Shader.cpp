#include "Shader.h"
#include "GLHeader.h"
#include "glm/glm.hpp"
#include "glm/gtc/type_ptr.hpp"
#include "GLCheck.h"
#include "GLResourceMan.h"
#include "PresetMan.h"
#include "ConsoleMan.h"
#include "System.h"
#include "RTEError.h"

#include "raylib/rlgl.h"

#include <cctype>
#include <cstddef>
#include <fstream>

using namespace RTE;

namespace {
	enum class EngineUniformSlot : std::size_t {
		Color = 0,
		BlendInvert,
		DrawMasked,
		Count
	};

	struct CachedProgramUniforms {
		std::array<GLint, static_cast<std::size_t>(EngineUniformSlot::Count)> m_Locations = {-1, -1, -1};
		std::array<bool, static_cast<std::size_t>(EngineUniformSlot::Count)> m_Cached = {false, false, false};
	};

	constexpr const char* c_EngineUniformNames[] = {"rteColor", "rteBlendInvert", "drawMasked"};

	// Keyed by GL program ID; a GL context loss that reuses program IDs must invalidate this cache.
	std::unordered_map<GLuint, CachedProgramUniforms>& CachedProgramUniformMap() {
		static auto* cache = new std::unordered_map<GLuint, CachedProgramUniforms>();
		return *cache;
	}

	GLint GetOrQueryEngineUniformLocation(GLuint programId, EngineUniformSlot slot) {
		CachedProgramUniforms& programUniforms = CachedProgramUniformMap()[programId];
		const std::size_t index = static_cast<std::size_t>(slot);
		if (!programUniforms.m_Cached[index]) {
			programUniforms.m_Locations[index] = glGetUniformLocation(programId, c_EngineUniformNames[index]);
			programUniforms.m_Cached[index] = true;
		}
		return programUniforms.m_Locations[index];
	}
} // namespace

ConcreteClassInfo(Shader, Entity, 0);

Shader::Shader() :
    m_ProgramID(0), m_TextureUniform(-1), m_ColorUniform(-1), m_TransformUniform(-1), m_ProjectionUniform(-1) {}

Shader::Shader(const std::string& vertexFilename, const std::string& fragPath) :
    m_ProgramID(g_GLResourceMan.MakeGLProgram()), m_TextureUniform(-1), m_ColorUniform(-1), m_TransformUniform(-1), m_ProjectionUniform(-1) {
	Compile(vertexFilename, fragPath);
}

Shader::~Shader() = default;

int Shader::ReadProperty(const std::string_view& propName, Reader& reader) {
	StartPropertyList(return Entity::ReadProperty(propName, reader));
	MatchProperty("VertexShader", { reader >> m_VertexPath; });
	MatchProperty("FragmentShader", { reader >> m_FragmentPath; });
	EndPropertyList;
}

int Shader::Save(Writer& writer) const {
	Entity::Save(writer);
	writer.NewPropertyWithValue("VertexShader", m_VertexPath);
	writer.NewPropertyWithValue("FragmentShader", m_FragmentPath);
	return 0;
}

int Shader::Create() {
	if (m_FragmentPath.empty() || m_VertexPath.empty()) {
		return -1;
	}
	m_ProgramID = g_GLResourceMan.MakeGLProgram();
	Compile(m_VertexPath, m_FragmentPath);
	return 0;
}

int Shader::Create(const Shader& ref) {
	Entity::Create(ref);
	m_VertexPath = ref.m_VertexPath;
	m_FragmentPath = ref.m_FragmentPath;
	m_ProgramID = ref.m_ProgramID;
	m_TextureUniform = ref.m_TextureUniform;
	m_ColorUniform = ref.m_ColorUniform;
	m_TransformUniform = ref.m_TransformUniform;
	m_UVTransformUniform = ref.m_UVTransformUniform;
	m_ProjectionUniform = ref.m_ProjectionUniform;
	std::copy(ref.m_Locations.begin(), ref.m_Locations.end(), m_Locations.begin());
	return 0;
}

bool Shader::Compile(const std::string& vertexPath, const std::string& fragPath) {
	assert(m_ProgramID != 0);
	m_UniformLocationCache.clear();
	InvalidateCachedUniformLocations(m_ProgramID);
	GLuint vertexShader = glCreateShader(GL_VERTEX_SHADER);
	GLuint fragmentShader = glCreateShader(GL_FRAGMENT_SHADER);
	bool result{false};

	std::string error;
	result = CompileShader(vertexShader, g_PresetMan.GetFullModulePath(vertexPath), error) && CompileShader(fragmentShader, g_PresetMan.GetFullModulePath(fragPath), error);
	if (result) {
		GL_CHECK(glBindAttribLocation(m_ProgramID, 0, "rteVertexPosition"));
		GL_CHECK(glBindAttribLocation(m_ProgramID, 1, "rteVertexTexUV"));
		GL_CHECK(glBindAttribLocation(m_ProgramID, 3, "rteVertexColor"));
		if (Link(vertexShader, fragmentShader)) {
			m_TextureUniform = GetUniformLocation("rteTexture");
			m_ColorUniform = GetUniformLocation("rteColor");
			m_TransformUniform = GetUniformLocation("rteTransform");
			m_UVTransformUniform = GetUniformLocation("rteUVTransform");
			m_ProjectionUniform = GetUniformLocation("rteProjection");
		} else {
		}
	} else {
		GL_CHECK(glDeleteShader(vertexShader));
		GL_CHECK(glDeleteShader(fragmentShader));

		RTEAbort("ERROR: Failed to compile shaders:\n" + error);
		return false;
	}

	ApplyDefaultUniforms();

	return true;
}

void Shader::Enable() {
	rlEnableShader(m_ProgramID);
}
void Shader::Begin() const {
	rlSetShader(m_ProgramID, m_Locations.data());
	glUseProgram(m_ProgramID);
}
void Shader::End() const {
	rlSetShader(rlGetShaderIdDefault(), rlGetShaderLocsDefault());
	rlDisableShader();
	rlClearActiveTextures();
}

GLint Shader::GetUniformLocation(const std::string& name) const {
	if (const auto cached = m_UniformLocationCache.find(name); cached != m_UniformLocationCache.end()) {
		return cached->second;
	}
	const GLint location = glGetUniformLocation(m_ProgramID, name.c_str());
	m_UniformLocationCache.emplace(name, location);
	return location;
}

GLint Shader::GetCachedColorUniformLocation(GLuint programId) { return GetOrQueryEngineUniformLocation(programId, EngineUniformSlot::Color); }

GLint Shader::GetCachedBlendInvertUniformLocation(GLuint programId) { return GetOrQueryEngineUniformLocation(programId, EngineUniformSlot::BlendInvert); }

GLint Shader::GetCachedDrawMaskedUniformLocation(GLuint programId) { return GetOrQueryEngineUniformLocation(programId, EngineUniformSlot::DrawMasked); }

void Shader::InvalidateCachedUniformLocations(GLuint programId) {
	std::unordered_map<GLuint, CachedProgramUniforms>& cache = CachedProgramUniformMap();
	if (programId == 0) {
		cache.clear();
	} else {
		cache.erase(programId);
	}
}

void Shader::SetBool(const std::string& name, bool value) const { GL_CHECK(glUniform1i(GetUniformLocation(name), static_cast<int>(value))); }

void Shader::SetInt(const std::string& name, int value) const { GL_CHECK(glUniform1i(GetUniformLocation(name), value)); }

void Shader::SetFloat(const std::string& name, float value) const { GL_CHECK(glUniform1f(GetUniformLocation(name), value)); }

void Shader::SetMatrix4f(const std::string& name, const glm::mat4& value) const { GL_CHECK(glUniformMatrix4fv(GetUniformLocation(name), 1, GL_FALSE, glm::value_ptr(value))); }

void Shader::SetVector2f(const std::string& name, const glm::vec2& value) const { GL_CHECK(glUniform2fv(GetUniformLocation(name), 1, glm::value_ptr(value))); }

void Shader::SetVector3f(const std::string& name, const glm::vec3& value) const { GL_CHECK(glUniform3fv(GetUniformLocation(name), 1, glm::value_ptr(value))); }

void Shader::SetVector4f(const std::string& name, const glm::vec4& value) const { GL_CHECK(glUniform4fv(GetUniformLocation(name), 1, glm::value_ptr(value))); }

void Shader::SetBool(int32_t uniformLoc, bool value) const { GL_CHECK(glUniform1i(uniformLoc, value)); }

void Shader::SetInt(int32_t uniformLoc, int value) const { GL_CHECK(glUniform1i(uniformLoc, value)); }

void Shader::SetFloat(int32_t uniformLoc, float value) const { GL_CHECK(glUniform1f(uniformLoc, value)); }

void Shader::SetMatrix4f(int32_t uniformLoc, const glm::mat4& value) const { GL_CHECK(glUniformMatrix4fv(uniformLoc, 1, GL_FALSE, glm::value_ptr(value))); }

void Shader::SetVector2f(int32_t uniformLoc, const glm::vec2& value) const { GL_CHECK(glUniform2fv(uniformLoc, 1, glm::value_ptr(value))); }

void Shader::SetVector3f(int32_t uniformLoc, const glm::vec3& value) const { GL_CHECK(glUniform3fv(uniformLoc, 1, glm::value_ptr(value))); }

void Shader::SetVector4f(int32_t uniformLoc, const glm::vec4& value) const { GL_CHECK(glUniform4fv(uniformLoc, 1, glm::value_ptr(value))); }

std::string Shader::PreprocessSourceForOpenGLES(const std::string& source, bool isFragment) {
	const std::string desktopVersion = "#version 330 core";
	const size_t versionPosition = source.find(desktopVersion);
	if (versionPosition == std::string::npos) {
		return source;
	}

	// GLSL ES requires #version on the very first line, so drop leading comments/whitespace and hoist the version line.
	const size_t lineEnd = source.find('\n', versionPosition);
	const std::string body = lineEnd == std::string::npos ? std::string() : source.substr(lineEnd + 1);

	std::string filteredBody;
	filteredBody.reserve(body.size());
	size_t lineStart = 0;
	while (lineStart < body.size()) {
		const size_t nextLineStart = body.find('\n', lineStart);
		const size_t lineContentEnd = nextLineStart == std::string::npos ? body.size() : nextLineStart;
		const size_t nextLine = nextLineStart == std::string::npos ? body.size() : nextLineStart + 1;

		size_t trimmedStart = lineStart;
		while (trimmedStart < lineContentEnd && (body[trimmedStart] == ' ' || body[trimmedStart] == '\t' || body[trimmedStart] == '\r')) {
			++trimmedStart;
		}
		const bool isExtensionDirective = lineContentEnd - trimmedStart >= 10 && body.compare(trimmedStart, 10, "#extension") == 0 &&
		                                  (trimmedStart + 10 == lineContentEnd || std::isspace(static_cast<unsigned char>(body[trimmedStart + 10])));
		if (!isExtensionDirective) {
			filteredBody.append(body, lineStart, nextLine - lineStart);
		}
		lineStart = nextLine;
	}

	std::string result = "#version 300 es\n";
	if (isFragment) {
		result += "#ifdef GL_KHR_blend_equation_advanced\n";
		result += "#extension GL_KHR_blend_equation_advanced : enable\n";
		result += "#endif\n";
		result += "precision highp float;\n";
		result += "precision highp int;\n";
	}
	result += filteredBody;
	return result;
}

bool Shader::CompileShader(GLuint shaderID, const std::string& filename, std::string& error) {
	if (!System::PathExistsCaseSensitive(filename)) {
		error += "File " + filename + " doesn't exist.";
		return false;
	}

	std::ifstream file(filename);
	std::ostringstream dataStream;

	dataStream << file.rdbuf();

	std::string dataString = dataStream.str();

#ifdef __ANDROID__
	// Desktop shaders target GLSL 330 core; OpenGL ES 3 needs GLSL 300 es with explicit precision and portable extensions.
	const bool isFragment = filename.size() >= 5 && filename.compare(filename.size() - 5, 5, ".frag") == 0;
	dataString = PreprocessSourceForOpenGLES(dataString, isFragment);
#endif

	const char* data = dataString.c_str();

	GL_CHECK(glShaderSource(shaderID, 1, &data, nullptr));
	GL_CHECK(glCompileShader(shaderID));
	GLint success;
	GL_CHECK(glGetShaderiv(shaderID, GL_COMPILE_STATUS, &success));

	if (success == GL_FALSE) {
		GLint infoLength;
		error += "\nFailed to compile " + filename + ":\n";
		size_t errorPrevLen = error.size();
		GL_CHECK(glGetShaderiv(shaderID, GL_INFO_LOG_LENGTH, &infoLength));
		error.resize(errorPrevLen + infoLength);
		GL_CHECK(glGetShaderInfoLog(shaderID, infoLength, &infoLength, error.data() + errorPrevLen));
		return false;
	}

	return true;
}

bool Shader::Link(GLuint vtxShader, GLuint fragShader) {
	GL_CHECK(glAttachShader(m_ProgramID, vtxShader));
	GL_CHECK(glAttachShader(m_ProgramID, fragShader));

	GL_CHECK(glLinkProgram(m_ProgramID));

	GL_CHECK(glDetachShader(m_ProgramID, vtxShader));
	GL_CHECK(glDetachShader(m_ProgramID, fragShader));
	GL_CHECK(glDeleteShader(vtxShader));
	GL_CHECK(glDeleteShader(fragShader));

	GLint linkStatus = GL_FALSE;
	GL_CHECK(glGetProgramiv(m_ProgramID, GL_LINK_STATUS, &linkStatus));
	if (linkStatus != GL_TRUE) {
		GLint infoLength = 0;
		GL_CHECK(glGetProgramiv(m_ProgramID, GL_INFO_LOG_LENGTH, &infoLength));
		std::string info(std::max(1, infoLength), '\0');
		GL_CHECK(glGetProgramInfoLog(m_ProgramID, infoLength, &infoLength, info.data()));
		g_ConsoleMan.PrintString("ERROR: Failed to link shader program: " + info);
		return false;
	}
	return true;
}

void Shader::ApplyDefaultUniforms() {
	for (int location = 0; location < RL_SHADER_LOC_COUNT; ++location) {
		m_Locations[location] = -1;
	}
	m_Locations[RL_SHADER_LOC_VERTEX_POSITION] = 0;
	m_Locations[RL_SHADER_LOC_VERTEX_TEXCOORD01] = 1;
	m_Locations[RL_SHADER_LOC_VERTEX_COLOR] = 2;
	m_Locations[RL_SHADER_LOC_MATRIX_MVP] = GetUniformLocation("rteModelViewProjection");
	m_Locations[RL_SHADER_LOC_MATRIX_VIEW] = GetUniformLocation("rteView");
	m_Locations[RL_SHADER_LOC_MATRIX_PROJECTION] = GetUniformLocation("rteProjection");
	m_Locations[RL_SHADER_LOC_MATRIX_MODEL] = GetUniformLocation("rteModel");
	m_Locations[RL_SHADER_LOC_COLOR_DIFFUSE] = GetUniformLocation("rteColor");
	m_Locations[RL_SHADER_LOC_MAP_DIFFUSE] = GetUniformLocation("rteTexture");
	Enable();
	SetMatrix4f(m_Locations[RL_SHADER_LOC_MATRIX_MVP], glm::mat4(1.0f));
	SetMatrix4f(m_Locations[RL_SHADER_LOC_MATRIX_VIEW], glm::mat4(1.0f));
	SetMatrix4f(m_Locations[RL_SHADER_LOC_MATRIX_PROJECTION], glm::mat4(1.0f));
	SetMatrix4f(m_Locations[RL_SHADER_LOC_MATRIX_MODEL], glm::mat4(1.0f));
	SetVector4f(m_Locations[RL_SHADER_LOC_COLOR_DIFFUSE], glm::vec4(1.0f));
	SetInt(m_Locations[RL_SHADER_LOC_MAP_DIFFUSE], 0);
}
