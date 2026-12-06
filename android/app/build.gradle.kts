plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "app.lyroll.viewer"
    compileSdk = 34

    defaultConfig {
        applicationId = "app.lyroll.viewer"
        // Android 8.0. Chosen in docs/decisions.md; change there first.
        minSdk = 26
        targetSdk = 34
        versionCode = 1
        versionName = "0.1.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    implementation("androidx.activity:activity:1.9.2")
    // WebSocket client to the desktop.
    implementation("com.squareup.okhttp3:okhttp:4.12.0")
    // QR scanning for pairing.
    implementation("com.journeyapps:zxing-android-embedded:4.3.0")

    testImplementation("junit:junit:4.13.2")
    // Real JSON for the JVM unit tests; Android's built-in org.json is a stub there.
    testImplementation("org.json:json:20240303")
}
