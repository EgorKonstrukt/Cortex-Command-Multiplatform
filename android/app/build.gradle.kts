import java.security.MessageDigest
import org.gradle.api.tasks.Sync

plugins {
    id("com.android.application")
}

val repoRoot = rootProject.projectDir.resolve("..").canonicalFile
val dataDir = repoRoot.resolve("Data")
val generatedAssetsDir = layout.buildDirectory.dir("generated/assets").get().asFile
val generatedJniLibsDir = repoRoot.resolve("build-android/jniLibs")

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
        versionCode = 1
        versionName = "7.0.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("debug")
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

dependencies {
    implementation(files(repoRoot.resolve("external/lib/android/fmod.jar")))
}
