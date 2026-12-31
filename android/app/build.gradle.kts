plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

// shell.nix provides the NDK and the mipsel binutils wifi-sdr needs to assemble the chip's streamer
val ndkVer: String = System.getenv("FPVDROID_NDK_VERSION") ?: "28.2.13676358"
val mipsPrefix: String = System.getenv("FPVDROID_MIPS_PREFIX") ?: "mipsel-linux-gnu-"

// the commit the APK is built from, for the logs to say which build it is: its short hash, with "-dirty" when the
// checkout has changes not committed; "unknown" without git or its history (a source tarball)
val gitCommit: String = runCatching {
    providers.exec {
        commandLine("git", "describe", "--always", "--dirty", "--abbrev=8", "--exclude=*")
        isIgnoreExitValue = true
    }.standardOutput.asText.get().trim()
}.getOrNull()?.ifEmpty { null } ?: "unknown"

// the Android framework jar MenuScreenshotTest runs on (see testOptions)
val robolectricSdk: Configuration by configurations.creating

android {
    namespace = "com.fpvdroid.app"
    compileSdk = 35
    buildToolsVersion = "35.0.1"
    ndkVersion = ndkVer

    defaultConfig {
        applicationId = "com.fpvdroid.app"
        minSdk = 29
        targetSdk = 35
        // a push to main that changes the version gets a draft release from CI (.github/workflows/android.yml), which
        // reads the version back from the APK
        versionName = "1.4.0"
        // 1.2.3 -> 10203: each version's code is above the last one's, as Android needs to update the app in place.
        // A version of any other shape fails the build here (CI takes whatever the APK says).
        versionCode = Regex("""(\d+)\.(\d\d?)\.(\d\d?)""").matchEntire(versionName!!)?.destructured
            ?.let { (major, minor, patch) -> major.toInt() * 10000 + minor.toInt() * 100 + patch.toInt() }
            ?: error("versionName $versionName: must be X.Y.Z, with Y and Z under 100")
        buildConfigField("String", "GIT_COMMIT", "\"$gitCommit\"")
        buildConfigField("boolean", "RELEASE_KEY", "false")   // signed with the project's release key (buildTypes)
        // phones are arm64; -Pabi=x86_64 builds for an emulator on a PC
        ndk { abiFilters += listOf((findProperty("abi") as String?) ?: "arm64-v8a") }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    "-DCMAKE_BUILD_TYPE=Release",
                    "-DMIPS_AS=${mipsPrefix}as",
                    "-DMIPS_LD=${mipsPrefix}ld",
                    "-DMIPS_OBJCOPY=${mipsPrefix}objcopy",
                    "-DDEVOURER_LOG_MAX_LEVEL=INFO",
                )
                targets += listOf("fpvdroid")
            }
        }
    }
    buildFeatures { buildConfig = true }
    externalNativeBuild {
        cmake {
            path = file("../../native/CMakeLists.txt")
            version = "3.31.6"
        }
    }
    buildTypes {
        debug {
            // the DSP must run optimised even in debug builds
            externalNativeBuild { cmake { arguments += "-DCMAKE_BUILD_TYPE=Release" } }
        }
        release {
            isMinifyEnabled = false
            // the project's release key, which CI signs every published APK with, so that each one installs over the
            // last (docs/development.md: Releases); without FPVDROID_KEYSTORE, the local debug key
            signingConfig = System.getenv("FPVDROID_KEYSTORE")?.let { keystore ->
                buildConfigField("boolean", "RELEASE_KEY", "true")
                signingConfigs.create("release") {
                    storeFile = file(keystore)
                    storePassword = System.getenv("FPVDROID_KEYSTORE_PASSWORD")
                    keyAlias = "fpvdroid"
                    keyPassword = storePassword  // a PKCS12 keystore has the one password
                }
            } ?: signingConfigs.getByName("debug")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }
    testOptions {
        unitTests {
            isIncludeAndroidResources = true
            all { test ->
                // MenuScreenshotTest writes its PNGs here (gradle testDebugUnitTest -Pshots=/some/dir). Gradle does
                // not know of them as an output, so with -Pshots the tests run even when nothing has changed.
                (findProperty("shots") as String?)?.let {
                    test.systemProperty("fpvdroid.shots", it)
                    test.outputs.upToDateWhen { false }
                }
                // Robolectric's own downloader gets HTTP 429 from Maven Central's mirror here: let Gradle fetch the
                // Android 15 framework jar and run Robolectric offline against it
                test.inputs.files(robolectricSdk)
                test.doFirst {
                    test.systemProperty("robolectric.offline", "true")
                    test.systemProperty("robolectric.dependency.dir", robolectricSdk.singleFile.parent)
                }
            }
        }
    }
}

dependencies {
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.robolectric:robolectric:4.18.1")
    robolectricSdk("org.robolectric:android-all-instrumented:15-robolectric-14663667-2-i7") { isTransitive = false }
}
