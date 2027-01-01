plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

val questTiming = providers.gradleProperty("questTiming").orNull == "true"
val releaseTools = providers.gradleProperty("questTools").orNull == "true"
val ndkVer: String = System.getenv("FPVDROID_NDK_VERSION") ?: "28.2.13676358"
val mipsPrefix: String = System.getenv("FPVDROID_MIPS_PREFIX") ?: "mipsel-linux-gnu-"

// Developer reports identify the checkout by its short hash. Source archives may have no Git history.
val gitCommit: String = runCatching {
    providers.exec {
        commandLine("git", "describe", "--always", "--dirty", "--abbrev=8", "--exclude=*")
        isIgnoreExitValue = true
    }.standardOutput.asText.get().trim()
}.getOrNull()?.ifEmpty { null } ?: "unknown"

// Android framework for the Quest panel and receiver tests.
val robolectricSdk: Configuration by configurations.creating

// Select the platform-neutral Android helpers without pulling in phone activities or phone JNI.
val phone = rootProject.file("../../android/app/src")
fun sharedSources(name: String, tree: String, vararg files: String) = tasks.register<Sync>(name) {
    from(phone.resolve(tree)) { include(*files) }
    into(layout.buildDirectory.dir("generated/$name"))
}
val sharedApp = sharedSources("sharedApp", "main/java",
    "**/CaptureFiles.kt", "**/CaptureZip.kt", "**/ChannelRating.kt", "**/DevFolder.kt", "**/DvrFolder.kt", "**/OffUi.kt",
    "**/PhoneState.kt", "**/RateCheck.kt", "**/Spectrum.kt", "**/UsbReport.kt", "**/UsbVerdict.kt")
val sharedTests = sharedSources("sharedTests", "test/java",
    "**/CaptureZipTest.kt", "**/ChannelRatingTest.kt", "**/DvrKeepTest.kt", "**/DvrSoundTest.kt",
    "**/MicSoundTest.kt", "**/PhoneStateTest.kt")
val sharedRes = sharedSources("sharedRes", "main/res", "drawable/ic_launcher_*.xml",
    "mipmap-anydpi-v26/ic_launcher.xml", "values/ic_launcher_background.xml", "values/themes.xml",
    "xml/device_filter.xml")
sharedRes.configure {
    // Every supported headset can use the adaptive icon. Leave the phone's API qualifier in its tree.
    includeEmptyDirs = false
    eachFile {
        if (path == "mipmap-anydpi-v26/ic_launcher.xml") path = "mipmap-anydpi/ic_launcher.xml"
    }
}

android {
    namespace = "com.fpvdroid.app"
    compileSdk = 35
    buildToolsVersion = "35.0.1"
    ndkVersion = ndkVer

    sourceSets["main"].apply {
        manifest.srcFile("src/quest/AndroidManifest.xml")
        java.srcDir("src/quest/java")
        java.srcDir(sharedApp.map { it.destinationDir })
        res.srcDir(sharedRes.map { it.destinationDir })
        assets.srcDir(phone.resolve("main/assets"))
    }
    sourceSets["test"].java.srcDir("src/questTest/java")
    sourceSets["test"].java.srcDir(sharedTests.map { it.destinationDir })
    buildFeatures.prefab = true

    defaultConfig {
        applicationId = "com.fpvdroid.app.quest"
        minSdk = 29
        targetSdk = 35
        versionName = "1.4.0"
        // 1.2.3 -> 10203: each version's code is above the last one's, as Android needs to update the app in place.
        versionCode = Regex("""(\d+)\.(\d\d?)\.(\d\d?)""").matchEntire(versionName!!)?.destructured
            ?.let { (major, minor, patch) -> major.toInt() * 10000 + minor.toInt() * 100 + patch.toInt() }
            ?: error("versionName $versionName: must be X.Y.Z, with Y and Z under 100")
        buildConfigField("String", "GIT_COMMIT", "\"$gitCommit\"")
        buildConfigField("boolean", "QUEST_TIMING", "false")
        ndk {
            // Quest headsets are arm64. The native build has no ChromeOS target.
            //noinspection ChromeOsAbiSupport
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    // The DSP needs the same optimization in debug and release.
                    "-DCMAKE_BUILD_TYPE=Release",
                    "-DMIPS_AS=${mipsPrefix}as",
                    "-DMIPS_LD=${mipsPrefix}ld",
                    "-DMIPS_OBJCOPY=${mipsPrefix}objcopy",
                    "-DDEVOURER_LOG_MAX_LEVEL=SILENT",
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
            buildConfigField("boolean", "QUEST_TOOLS", "true")
            buildConfigField("boolean", "QUEST_TIMING", questTiming.toString())
            externalNativeBuild { cmake {
                arguments += "-DFPVDROID_QUEST_TOOLS=ON"
                arguments += "-DFPVDROID_QUEST_TRACE=" + if (questTiming) "ON" else "OFF"
            } }
        }
        release {
            buildConfigField("boolean", "QUEST_TOOLS", releaseTools.toString())
            externalNativeBuild { cmake {
                arguments += "-DFPVDROID_QUEST_TOOLS=" + if (releaseTools) "ON" else "OFF"
                arguments += "-DFPVDROID_QUEST_TRACE=OFF"
            } }
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "quest.pro")
            // Keep the same local signing identity unless a release keystore is provided.
            signingConfig = System.getenv("FPVDROID_KEYSTORE")?.let { keystore ->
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
                // QuestScreenshotTest writes its PNGs here (gradle testDebugUnitTest -Pshots=/some/dir). Gradle does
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

tasks.named("preBuild") { dependsOn(sharedApp, sharedTests, sharedRes) }

dependencies {
    implementation("org.khronos.openxr:openxr_loader_for_android:1.1.63")
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.robolectric:robolectric:4.17")
    robolectricSdk("org.robolectric:android-all-instrumented:15-robolectric-13954326-i7") { isTransitive = false }
}
