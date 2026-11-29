// Root build file: AGP + Kotlin plugin only. The app intentionally has NO
// external runtime dependencies (no AndroidX) to keep the APK small and to
// work well on low-end devices such as the Huawei Nova 2i.
plugins {
  id("com.android.application") version "8.5.2" apply false
  id("org.jetbrains.kotlin.android") version "1.9.24" apply false
}
