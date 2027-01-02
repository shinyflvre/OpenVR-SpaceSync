import java.util.Properties

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

val sample = providers.gradleProperty("sampleState").orElse("").get()
require(sample.matches(Regex("[a-z_]{0,48}")))

val release = Regex("VERSION=(\\d+)\\.(\\d+)\\.(\\d+)([^\"]*)\"").find(rootDir.resolve("../../build.bat").readText())!!.groupValues
val signing = rootDir.resolve("signing.properties").takeIf { it.exists() }?.let { file ->
    Properties().apply { file.inputStream().use { load(it) } }
}

android {
    namespace = "app.spacesync.headset"
    compileSdk = 35
    buildToolsVersion = "36.0.0"

    defaultConfig {
        ndk {
            abiFilters += "arm64-v8a"
        }
        applicationId = "app.spacesync.headset"
        minSdk = 29
        targetSdk = 35
        versionCode = release[1].toInt() * 10000 + release[2].toInt() * 100 + release[3].toInt()
        versionName = release.drop(1).take(3).joinToString(".") + release[4]
        buildConfigField("String", "SAMPLE_STATE", "\"\"")
    }
    signingConfigs {
        signing?.let {
            create("release") {
                storeFile = rootDir.resolve(it.getProperty("storeFile"))
                storePassword = it.getProperty("storePassword")
                keyAlias = it.getProperty("keyAlias")
                keyPassword = it.getProperty("keyPassword")
            }
        }
    }
    buildTypes {
        release {
            signingConfig = signingConfigs.getByName(if (signing == null) "debug" else "release")
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
        }
        debug {
            applicationIdSuffix = if (sample.isEmpty()) ".test" else ".sample"
            buildConfigField("String", "SAMPLE_STATE", "\"$sample\"")
        }
    }
    packaging {
        jniLibs.useLegacyPackaging = true
    }
    buildFeatures {
        compose = true
        buildConfig = true
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
kotlin {
    compilerOptions {
        jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17)
    }
}
dependencies {
    implementation(platform("androidx.compose:compose-bom:2024.12.01"))
    implementation("androidx.activity:activity-compose:1.9.3")
    implementation("androidx.lifecycle:lifecycle-viewmodel-ktx:2.8.7")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.foundation:foundation")
    implementation("androidx.compose.material3:material3")
}
