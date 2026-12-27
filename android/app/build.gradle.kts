plugins {
    id("com.android.application")
}

val vrrAssetDirectory = layout.buildDirectory.dir("generated/vrrAssets")
val syncAgentAssets = tasks.register<Sync>("syncAgentAssets") {
    from("../../assets/agents") {
        include("ct_sas.vrrmesh", "ct_sas.png")
        into("agents")
    }
    into(vrrAssetDirectory)
}

android {
    namespace = "com.vrr.mobile"
    compileSdk = 36

    defaultConfig {
        applicationId = "com.vrr.mobile"
        minSdk = 26
        targetSdk = 36
        versionCode = 1
        versionName = "1.0"
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    sourceSets["main"].assets.directories.add(vrrAssetDirectory.get().asFile.absolutePath)
}

kotlin {
    compilerOptions {
        jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17)
    }
}

tasks.named("preBuild").configure { dependsOn(syncAgentAssets) }

dependencies {
    implementation("androidx.core:core-ktx:1.17.0")
    implementation("androidx.activity:activity-ktx:1.12.4")
    testImplementation("junit:junit:4.13.2")
}
