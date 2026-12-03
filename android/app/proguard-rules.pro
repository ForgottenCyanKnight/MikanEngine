# Add project specific ProGuard rules here.
# By default, the flags in this file are appended to flags specified
# in the SDK directory.
# For more details, see
#   https://developer.android.com/build/shrink-code

# Keep SDL3 classes
-keep class org.libsdl.** { *; }

# EngineMain invokes this callback by name through JNI. There is no Java call
# site, so R8 would otherwise remove it and leave the native logo covering the
# running game indefinitely.
-keepclassmembers class com.mikanengine.MikanEngineActivity {
    public void hideNativeSplash();
    public void openBundledWebPage(java.lang.String, long);
}

# JNI exports resolve this class and its native read-only asset methods by name.
-keep class com.mikanengine.BundledWebPage { *; }
