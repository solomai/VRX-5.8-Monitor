# Java classes that C++ libraries look up by name. The names stay real: otherwise the crash log cannot be read
-dontobfuscate
-keep class org.qtproject.qt.android.** { *; }
-keep class org.vrx.** { *; }
