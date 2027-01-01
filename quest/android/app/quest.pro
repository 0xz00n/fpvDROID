# Keep the names used by JNI and the enum names stored in preferences.
-dontobfuscate

# The OpenXR loop in quest.cpp looks these up by name on the activity.
-keepclassmembers class com.fpvdroid.app.QuestActivity {
    boolean quit;
    void displayRates(float[]);
    void handTrackers(boolean, boolean);
    void drawPointer(android.view.Surface);
    void drawActivationPlane(android.view.Surface);
    void drawHandle(android.view.Surface);
    void attachVideo(android.view.Surface);
    void passthroughStatus(int);
    long frame(android.view.Surface, int, float, int, int, boolean, boolean, boolean, int, boolean);
}
