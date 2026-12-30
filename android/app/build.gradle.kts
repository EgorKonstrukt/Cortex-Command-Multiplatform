import java.io.File
import java.security.MessageDigest
import org.gradle.api.GradleException
import org.gradle.api.tasks.Sync

plugins {
    id("com.android.application")
}

val repoRoot = rootProject.projectDir.resolve("..").canonicalFile
val dataDir = repoRoot.resolve("Data")
val generatedAssetsDir = layout.buildDirectory.dir("generated/assets").get().asFile
val generatedJniLibsDir = repoRoot.resolve("build-android/jniLibs")

val androidVersionName = System.getenv("CCCP_VERSION_NAME")?.takeIf { it.isNotBlank() } ?: "7.1.0"
val androidVersionCode: Int = System.getenv("CCCP_VERSION_CODE")?.trim()?.takeIf { it.isNotEmpty() }?.let { raw ->
    val parsed = raw.toIntOrNull()
    if (parsed == null || parsed <= 0) {
        throw GradleException("CCCP_VERSION_CODE must be a positive integer (got '$raw').")
    }
    parsed
} ?: 1
val releaseKeystorePath = System.getenv("CCCP_ANDROID_KEYSTORE_PATH")
val releaseKeystoreFile = releaseKeystorePath?.takeIf { it.isNotBlank() }?.let { raw ->
    val candidate = File(raw)
    if (candidate.isAbsolute) candidate else repoRoot.resolve(raw)
}
val releaseKeystorePassword = System.getenv("CCCP_ANDROID_KEYSTORE_PASSWORD")
val releaseKeyAlias = System.getenv("CCCP_ANDROID_KEY_ALIAS")
val releaseKeyPassword = System.getenv("CCCP_ANDROID_KEY_PASSWORD")
val hasReleaseSigning = !releaseKeystorePath.isNullOrBlank() &&
    !releaseKeystorePassword.isNullOrBlank() &&
    !releaseKeyAlias.isNullOrBlank() &&
    !releaseKeyPassword.isNullOrBlank()

fun requireReleaseSigning() {
    if (!hasReleaseSigning) {
        throw GradleException(
            "Release signing is not configured. Set CCCP_ANDROID_KEYSTORE_PATH, " +
                "CCCP_ANDROID_KEYSTORE_PASSWORD, CCCP_ANDROID_KEY_ALIAS and CCCP_ANDROID_KEY_PASSWORD " +
                "(the CI workflow maps these from ANDROID_KEYSTORE_* secrets)."
        )
    }
}

val releaseTaskPattern = Regex("(assemble|bundle|package|install).*Release", RegexOption.IGNORE_CASE)
if (gradle.startParameter.taskNames.any { releaseTaskPattern.containsMatchIn(it) }) {
    requireReleaseSigning()
}

val prepareDataAssets by tasks.registering(Sync::class) {
    from(dataDir) { into("Data") }
    into(generatedAssetsDir)
}

val prepareAssetManifest by tasks.registering {
    dependsOn(prepareDataAssets)
    val outDir = generatedAssetsDir
    inputs.dir(dataDir)
    outputs.file(outDir.resolve("asset_manifest.txt"))
    doLast {
        val files = dataDir.walkTopDown()
            .filter { it.isFile }
            .sortedBy { it.relativeTo(dataDir).invariantSeparatorsPath }
            .toList()
        val manifest = StringBuilder()
        val digest = MessageDigest.getInstance("SHA-256")
        for (file in files) {
            val relative = file.relativeTo(dataDir).invariantSeparatorsPath
            manifest.append("Data/").append(relative).append('\n')
            digest.update(relative.toByteArray(Charsets.UTF_8))
            digest.update(file.length().toString().toByteArray(Charsets.UTF_8))
            digest.update(file.lastModified().toString().toByteArray(Charsets.UTF_8))
        }
        val version = digest.digest().joinToString("") { "%02x".format(it) }
        outDir.mkdirs()
        outDir.resolve("asset_manifest.txt").writeText("version $version\n$manifest")
    }
}

tasks.configureEach {
    if (name.startsWith("merge") && name.endsWith("Assets")) {
        dependsOn(prepareAssetManifest)
    }
}

android {
    namespace = "com.cortexcommand.android"
    compileSdk = 37
    compileSdkMinor = 0
    ndkVersion = "30.0.16248370"

    defaultConfig {
        applicationId = "com.cortexcommand.android"
        minSdk = 24
        targetSdk = 36
        versionCode = androidVersionCode
        versionName = androidVersionName
    }

    signingConfigs {
        if (hasReleaseSigning) {
            create("release") {
                storeFile = releaseKeystoreFile!!
                storePassword = releaseKeystorePassword!!
                keyAlias = releaseKeyAlias!!
                keyPassword = releaseKeyPassword!!
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            if (hasReleaseSigning) {
                signingConfig = signingConfigs.getByName("release")
            }
        }
    }

    sourceSets {
        getByName("main") {
            assets.srcDir(generatedAssetsDir)
            jniLibs.srcDir(generatedJniLibsDir)
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    lint {
        checkReleaseBuilds = false
        abortOnError = false
    }
}

val verifyReleaseSigning by tasks.registering {
    group = "verification"
    description = "Fails closed when release signing environment variables are not configured."
    doLast {
        requireReleaseSigning()
        if (!releaseKeystoreFile!!.isFile) {
            throw GradleException("CCCP_ANDROID_KEYSTORE_PATH does not point to a readable keystore file.")
        }
    }
}

tasks.configureEach {
    if (Regex("^(assemble|bundle|package|install).*Release.*", RegexOption.IGNORE_CASE).matches(name)) {
        dependsOn(verifyReleaseSigning)
    }
}


