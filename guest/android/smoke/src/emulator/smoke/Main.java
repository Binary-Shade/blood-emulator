package emulator.smoke;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.os.Bundle;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

/** Shows every touch and keeps two counters on disk. All results go to logcat with the tag SMOKE. */
public class Main extends Activity {
    static final String TAG = "SMOKE";
    SharedPreferences prefs;
    Pad pad;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        prefs = getSharedPreferences("counters", MODE_PRIVATE);
        int launches = prefs.getInt("launches", 0) + 1;
        prefs.edit().putInt("launches", launches).commit();
        pad = new Pad(this);
        setContentView(pad);
        Log.i(TAG, "start launches=" + launches + " taps=" + prefs.getInt("taps", 0));
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        Log.i(TAG, "key code=" + event.getKeyCode() + " action=" + event.getAction() + " char=" + event.getUnicodeChar());
        pad.key = KeyEvent.keyCodeToString(event.getKeyCode());
        pad.invalidate();
        return super.dispatchKeyEvent(event);
    }

    class Pad extends View {
        final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        MotionEvent last;
        String key = "none";

        Pad(Context context) { super(context); }

        @Override public boolean onTouchEvent(MotionEvent event) {
            if (last != null) last.recycle();
            last = MotionEvent.obtain(event);
            int action = event.getActionMasked();
            if (action != MotionEvent.ACTION_MOVE) {
                Log.i(TAG, "touch " + MotionEvent.actionToString(event.getAction()) + " x=" + Math.round(event.getRawX())
                        + " y=" + Math.round(event.getRawY()) + " pointers=" + event.getPointerCount());
            }
            if (action == MotionEvent.ACTION_UP) {
                int taps = prefs.getInt("taps", 0) + 1;
                boolean saved = prefs.edit().putInt("taps", taps).commit();
                Log.i(TAG, "tap taps=" + taps + " saved=" + saved);
            }
            invalidate();
            return true;
        }

        @Override protected void onDraw(Canvas canvas) {
            canvas.drawColor(Color.rgb(18, 32, 47));
            paint.setColor(Color.WHITE);
            paint.setTextSize(48);
            canvas.drawText("Taps " + prefs.getInt("taps", 0) + "   Launches " + prefs.getInt("launches", 0) + "   Key " + key, 60, 140, paint);
            if (last == null) return;
            boolean up = last.getActionMasked() == MotionEvent.ACTION_UP;
            for (int i = 0; i < last.getPointerCount(); i++) {
                paint.setColor(up ? Color.GRAY : Color.rgb(255, 160, 40));
                canvas.drawCircle(last.getX(i), last.getY(i), 50, paint);
            }
        }
    }
}
