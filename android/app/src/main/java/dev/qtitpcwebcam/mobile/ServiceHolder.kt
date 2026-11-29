package dev.qtitpcwebcam.mobile

/** Holds the running CameraStreamingService instance for UI decision plumbing. */
object ServiceHolder {
  @Volatile var instance: dev.qtitpcwebcam.mobile.service.CameraStreamingService? = null
}
