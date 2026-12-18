package org.surrealengine.xcomenforcer;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

import org.libsdl.app.SDLActivity;

import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

public class TouchOverlayView extends View {

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private int widthPx;
    private int heightPx;

    private boolean joyActive = false;
    private int joyPointer = -1;
    private float joyBaseX;
    private float joyBaseY;
    private float joyKnobX;
    private float joyKnobY;
    private float joyRadius;
    private float knobRadius;
    private boolean joyUp;
    private boolean joyDown;
    private boolean joyLeft;
    private boolean joyRight;

    private final Set<Integer> aimPointers = new HashSet<>();

    private float fireCx;
    private float fireCy;
    private float jumpCx;
    private float jumpCy;
    private float duckCx;
    private float duckCy;
    private float buttonRadius;
    private float topReserved;

    private final Map<Integer, Integer> buttonByPointer = new HashMap<>();
    private boolean firePressed;
    private boolean jumpPressed;
    private boolean duckPressed;

    // True while the game is showing a menu or dialog. The action buttons
    // (JUMP, DUCK, FIRE) are hidden then, so they cannot cover menu controls.
    private boolean menuOpen = true;

    public TouchOverlayView(Context context) {
        super(context);
        setFocusable(false);
        setClickable(false);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(4f);
        textPaint.setColor(Color.WHITE);
        textPaint.setTextAlign(Paint.Align.CENTER);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        widthPx = w;
        heightPx = h;
        float base = Math.min(w, h);
        joyRadius = base * 0.12f;
        knobRadius = joyRadius * 0.45f;
        buttonRadius = base * 0.08f;
        float margin = buttonRadius * 1.4f;
        fireCx = w - margin - buttonRadius;
        fireCy = h - margin - buttonRadius;
        jumpCx = fireCx - buttonRadius * 2.6f;
        jumpCy = fireCy - buttonRadius * 2.6f;
        duckCx = fireCx - buttonRadius * 2.6f;
        duckCy = fireCy;
        textPaint.setTextSize(buttonRadius * 0.55f);
        topReserved = heightPx * 0.12f;
    }

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        // Never leave a key or touch down when the view goes away.
        releaseAll();
    }

    private void refreshMenuState() {
        try {
            boolean nowOpen = MainActivity.nativeIsMenuOpen();
            if (nowOpen != menuOpen) {
                menuOpen = nowOpen;
                if (menuOpen)
                    releaseAll();
                invalidate();
            }
        } catch (Throwable ignored) {
            // The native side may not be ready yet; keep the last state.
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        refreshMenuState();

        // Menus use the normal SDL touch to mouse path. Do not draw or hold
        // any in-game control while a menu is open.
        if (menuOpen) {
            if (joyActive || firePressed || jumpPressed || duckPressed)
                releaseAll();
            return;
        }

        if (joyActive) {
            paint.setStyle(Paint.Style.STROKE);
            paint.setColor(Color.argb(120, 255, 255, 255));
            canvas.drawCircle(joyBaseX, joyBaseY, joyRadius, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Color.argb(160, 255, 255, 255));
            canvas.drawCircle(joyKnobX, joyKnobY, knobRadius, paint);
        }

        // Hide the action buttons while a menu or dialog is open.
        if (!menuOpen) {
            drawButton(canvas, fireCx, fireCy, buttonRadius, "FIRE", firePressed);
            drawButton(canvas, jumpCx, jumpCy, buttonRadius, "JUMP", jumpPressed);
            drawButton(canvas, duckCx, duckCy, buttonRadius, "DUCK", duckPressed);
        }
    }

    private void drawButton(Canvas canvas, float cx, float cy, float r, String label, boolean pressed) {
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(pressed ? Color.argb(180, 255, 255, 255) : Color.argb(100, 255, 255, 255));
        canvas.drawCircle(cx, cy, r, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setColor(Color.argb(180, 255, 255, 255));
        canvas.drawCircle(cx, cy, r, paint);
        canvas.drawText(label, cx, cy + textPaint.getTextSize() * 0.35f, textPaint);
    }

    private boolean inCircle(float x, float y, float cx, float cy, float r) {
        float dx = x - cx;
        float dy = y - cy;
        return dx * dx + dy * dy <= r * r * 1.4f * 1.4f;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        refreshMenuState();
        // On menus and dialogs let the event go to the SDL view below, so a
        // tap is handled at the same screen position where the menu button is
        // drawn. The menu windows scale the coordinates themselves.
        if (menuOpen) {
            releaseAll();
            return false;
        }

        int action = e.getActionMasked();
        int index = e.getActionIndex();
        int pointerId = e.getPointerId(index);

        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            float x = e.getX(index);
            float y = e.getY(index);

            // Leave the top utility bar tappable.
            if (y < topReserved) {
                return false;
            }

            if (!menuOpen && inCircle(x, y, fireCx, fireCy, buttonRadius)) {
                buttonByPointer.put(pointerId, 0);
                pressFire(true);
                return true;
            }
            if (!menuOpen && inCircle(x, y, jumpCx, jumpCy, buttonRadius)) {
                buttonByPointer.put(pointerId, 1);
                pressJump(true);
                return true;
            }
            if (!menuOpen && inCircle(x, y, duckCx, duckCy, buttonRadius)) {
                buttonByPointer.put(pointerId, 2);
                pressDuck(true);
                return true;
            }

            if (x < widthPx * 0.45f && y > heightPx * 0.55f && !joyActive) {
                joyActive = true;
                joyPointer = pointerId;
                joyBaseX = x;
                joyBaseY = y;
                joyKnobX = x;
                joyKnobY = y;
                updateJoystick(0, 0);
                invalidate();
                return true;
            }

            if (x < widthPx * 0.45f) {
                return false;
            }
            aimPointers.add(pointerId);
            sendAim(pointerId, MotionEvent.ACTION_DOWN, x, y);
            invalidate();
            return true;
        }

        if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < e.getPointerCount(); i++) {
                int id = e.getPointerId(i);
                float x = e.getX(i);
                float y = e.getY(i);
                if (id == joyPointer && joyActive) {
                    joyKnobX = x;
                    joyKnobY = y;
                    float dx = x - joyBaseX;
                    float dy = y - joyBaseY;
                    float dist = (float) Math.hypot(dx, dy);
                    if (dist > joyRadius) {
                        float k = joyRadius / dist;
                        joyKnobX = joyBaseX + dx * k;
                        joyKnobY = joyBaseY + dy * k;
                        dx = joyKnobX - joyBaseX;
                        dy = joyKnobY - joyBaseY;
                    }
                    updateJoystick(dx, dy);
                } else if (aimPointers.contains(id)) {
                    sendAim(id, MotionEvent.ACTION_MOVE, x, y);
                }
            }
            invalidate();
            return true;
        }

        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP
                || action == MotionEvent.ACTION_CANCEL) {
            if (pointerId == joyPointer) {
                joyActive = false;
                joyPointer = -1;
                releaseJoystick();
            }
            if (aimPointers.remove(pointerId)) {
                float x = e.getX(index);
                float y = e.getY(index);
                sendAim(pointerId, MotionEvent.ACTION_UP, x, y);
            }
            Integer button = buttonByPointer.remove(pointerId);
            if (button != null) {
                if (button == 0) pressFire(false);
                if (button == 1) pressJump(false);
                if (button == 2) pressDuck(false);
            }

            if (action == MotionEvent.ACTION_CANCEL) {
                releaseAll();
            }
            invalidate();
            return true;
        }

        return true;
    }

    private void updateJoystick(float dx, float dy) {
        float dead = joyRadius * 0.25f;
        boolean newUp = dy < -dead;
        boolean newDown = dy > dead;
        boolean newLeft = dx < -dead;
        boolean newRight = dx > dead;

        if (newUp != joyUp) {
            joyUp = newUp;
            if (joyUp) {
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_DPAD_UP);
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_W);
            } else {
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_DPAD_UP);
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_W);
            }
        }
        if (newDown != joyDown) {
            joyDown = newDown;
            if (joyDown) {
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_DPAD_DOWN);
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_S);
            } else {
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_DPAD_DOWN);
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_S);
            }
        }
        if (newLeft != joyLeft) {
            joyLeft = newLeft;
            if (joyLeft) {
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_DPAD_LEFT);
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_A);
            } else {
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_DPAD_LEFT);
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_A);
            }
        }
        if (newRight != joyRight) {
            joyRight = newRight;
            if (joyRight) {
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_DPAD_RIGHT);
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_D);
            } else {
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_DPAD_RIGHT);
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_D);
            }
        }
    }

    private void releaseJoystick() {
        if (joyUp) {
            joyUp = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_DPAD_UP);
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_W);
        }
        if (joyDown) {
            joyDown = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_DPAD_DOWN);
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_S);
        }
        if (joyLeft) {
            joyLeft = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_DPAD_LEFT);
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_A);
        }
        if (joyRight) {
            joyRight = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_DPAD_RIGHT);
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_D);
        }
    }

    private void releaseAll() {
        releaseJoystick();
        aimPointers.clear();
        if (firePressed) pressFire(false);
        if (jumpPressed) pressJump(false);
        if (duckPressed) pressDuck(false);
        buttonByPointer.clear();
    }

    private void sendAim(int pointerId, int action, float x, float y) {
        int sdlPointer = pointerId + 10;
        float nx = x / (float) widthPx;
        float ny = y / (float) heightPx;
        if (nx < 0f) nx = 0f;
        if (ny < 0f) ny = 0f;
        if (nx > 1f) nx = 1f;
        if (ny > 1f) ny = 1f;
        SDLActivity.onNativeTouch(1, sdlPointer, action, nx, ny, 1.0f);
    }

    private void pressFire(boolean pressed) {
        firePressed = pressed;
        int action = pressed ? MotionEvent.ACTION_DOWN : MotionEvent.ACTION_UP;
        SDLActivity.onNativeTouch(1, 999, action, 0.5f, 0.5f, 1.0f);
        invalidate();
    }

    private void pressJump(boolean pressed) {
        jumpPressed = pressed;
        if (pressed) SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_SPACE);
        else SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_SPACE);
        invalidate();
    }

    private void pressDuck(boolean pressed) {
        duckPressed = pressed;
        if (pressed) SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_CTRL_LEFT);
        else SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_CTRL_LEFT);
        invalidate();
    }
}
