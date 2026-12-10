plugins{id("com.android.application");id("org.jetbrains.kotlin.android")}
android{
  namespace="com.example.tiff2png";compileSdk=36
  defaultConfig{
    applicationId="com.example.tiff2png";minSdk=26;targetSdk=36;versionCode=8;versionName="2.2"
    ndk{abiFilters+="arm64-v8a"}   // 64-bit ARM only (Snapdragon 8s Gen 3 on Honor 200 Pro)
  }
  externalNativeBuild{cmake{path=file("src/main/cpp/CMakeLists.txt")}}
  buildTypes{release{isMinifyEnabled=false;signingConfig=signingConfigs.getByName("debug")}}
  compileOptions{sourceCompatibility=JavaVersion.VERSION_17;targetCompatibility=JavaVersion.VERSION_17}
  kotlinOptions{jvmTarget="17"}
  lint{checkReleaseBuilds=false;abortOnError=false}
}
dependencies{implementation("androidx.activity:activity-ktx:1.9.0")}
