package local.thps3;

import android.os.Bundle;
import android.system.Os;
import android.util.Log;
import android.view.View;
import android.view.WindowManager;

import java.io.File;
import java.nio.file.Files;

import org.libsdl.app.SDLActivity;

/** SDL's activity with the app's folders in the environment; the game is libmain.so. */
public class GameActivity extends SDLActivity {
    private static final String TAG = "thps3";
    private boolean playing;

    @Override
    protected void onCreate(Bundle state) {
        File files = getExternalFilesDir(null);
        playing = new File(files, "game_files/default.xbe").canRead();
        try {
            Os.setenv("RECOMP_ANDROID_DIR", files.getAbsolutePath(), true);
            Os.setenv("XDG_DATA_HOME", files.getAbsolutePath(), true);
            Os.setenv("XDG_CACHE_HOME", getCacheDir().getAbsolutePath(), true);
            Os.setenv("HOME", getFilesDir().getAbsolutePath(), true);
            Os.setenv("RECOMP_RENDER_SHADER_CACHE", new File(getFilesDir(), "graphics").getAbsolutePath(), true);
            // env.txt: KEY=VALUE lines the user keeps; test-env.txt: one start only (bench.sh)
            readEnv(new File(files, "env.txt"));
            File test = new File(files, "test-env.txt");
            readEnv(test);
            test.delete();
        } catch (Exception e) {
            Log.e(TAG, "environment: " + e);
        }
        super.onCreate(state);
    }

    private static void readEnv(File f) throws Exception {
        if (!f.isFile()) {
            return;
        }
        for (String line : Files.readAllLines(f.toPath())) {
            int eq = line.indexOf('=');
            if (eq > 0 && !line.startsWith("#")) {
                Os.setenv(line.substring(0, eq).trim(), line.substring(eq + 1).trim(), true);
                Log.i(TAG, f.getName() + ": " + line);
            }
        }
    }

    @Override
    public void loadLibraries() {
        if (!playing) {     // SDL shows this text in a dialog and closes the app
            throw new UnsatisfiedLinkError(getString(R.string.no_files, getExternalFilesDir(null)));
        }
        super.loadLibraries();
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }

    // Landscape either way up, whatever SDL works out from the window size.
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
    }

    @Override
    public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (focus) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.flags |= WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON;
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        }
    }

    /** The native code runs once a process: the next start needs a new one. */
    @Override
    protected void onDestroy() {
        super.onDestroy();      // waits for the game's thread
        if (isFinishing() && playing) {
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }
}
