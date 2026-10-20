package com.boxdebug.layout;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.view.View;

/** 顶部栏图标：搜索、关注、日志、设置。全部用 Canvas 绘制，保持单色 GameGuardian 风格。 */
public final class NavIconView extends View {

    public static final int ICON_SEARCH = 0;
    public static final int ICON_STAR = 1;
    public static final int ICON_LOG = 2;
    public static final int ICON_SETTINGS = 3;

    private final int icon;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private boolean active;

    public NavIconView(Context context, int icon) {
        super(context);
        this.icon = icon;
        setClickable(true);
        setFocusable(true);
        setContentDescription(descriptionFor(icon));
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeJoin(Paint.Join.ROUND);
    }

    public void setActive(boolean active) {
        if (this.active != active) {
            this.active = active;
            invalidate();
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float width = getWidth();
        float height = getHeight();
        float size = Math.min(width, height);
        float cx = width / 2f;
        float cy = height / 2f;
        float density = getResources().getDisplayMetrics().density;

        paint.setColor(active ? Ui.TEXT : Ui.TEXT_DIM);
        paint.setStrokeWidth(1.8f * density);
        paint.setStyle(Paint.Style.STROKE);

        if (icon == ICON_SEARCH) {
            float radius = size * 0.135f;
            canvas.drawCircle(cx - size * 0.025f, cy - size * 0.025f, radius, paint);
            canvas.drawLine(cx + size * 0.075f, cy + size * 0.075f,
                    cx + size * 0.205f, cy + size * 0.205f, paint);
        } else if (icon == ICON_STAR) {
            Path path = new Path();
            float outer = size * 0.235f;
            float inner = size * 0.105f;
            for (int i = 0; i < 10; i++) {
                double angle = -Math.PI / 2 + i * Math.PI / 5;
                float radius = (i % 2 == 0) ? outer : inner;
                float x = cx + (float) (Math.cos(angle) * radius);
                float y = cy + (float) (Math.sin(angle) * radius);
                if (i == 0) {
                    path.moveTo(x, y);
                } else {
                    path.lineTo(x, y);
                }
            }
            path.close();
            if (active) {
                paint.setStyle(Paint.Style.FILL);
                canvas.drawPath(path, paint);
                paint.setStyle(Paint.Style.STROKE);
            } else {
                canvas.drawPath(path, paint);
            }
        } else if (icon == ICON_LOG) {
            float left = cx - size * 0.195f;
            float right = cx + size * 0.195f;
            float top = cy - size * 0.245f;
            float bottom = cy + size * 0.245f;
            RectF rect = new RectF(left, top, right, bottom);
            canvas.drawRoundRect(rect, 2f * density, 2f * density, paint);
            canvas.drawLine(left + size * 0.08f, top + size * 0.115f,
                    right - size * 0.08f, top + size * 0.115f, paint);
            canvas.drawLine(left + size * 0.08f, top + size * 0.205f,
                    right - size * 0.08f, top + size * 0.205f, paint);
            canvas.drawLine(left + size * 0.08f, top + size * 0.295f,
                    right - size * 0.15f, top + size * 0.295f, paint);
        } else {
            float left = cx - size * 0.205f;
            float right = cx + size * 0.205f;
            float[] ys = {cy - size * 0.145f, cy, cy + size * 0.145f};
            float[] knobs = {cx - size * 0.075f, cx + size * 0.095f, cx - size * 0.015f};
            for (int i = 0; i < 3; i++) {
                canvas.drawLine(left, ys[i], right, ys[i], paint);
                paint.setStyle(Paint.Style.FILL);
                canvas.drawCircle(knobs[i], ys[i], size * 0.045f, paint);
                paint.setStyle(Paint.Style.STROKE);
            }
        }

        if (active) {
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Ui.TEXT);
            canvas.drawRect(cx - size * 0.15f, height - 2.5f * density,
                    cx + size * 0.15f, height - 0.5f * density, paint);
        }
    }

    private static String descriptionFor(int icon) {
        switch (icon) {
            case ICON_SEARCH:
                return "搜索";
            case ICON_STAR:
                return "收藏";
            case ICON_LOG:
                return "日志";
            default:
                return "设置";
        }
    }
}
