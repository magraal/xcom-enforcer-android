# Keep the SDL and game entry classes. The native code loads them by name.
-keep class org.libsdl.app.** { *; }
-keep class org.surrealengine.xcomenforcer.** { *; }
-keepclasseswithmembernames class * {
    native <methods>;
}
