package xin.micro.blackboxa.widget;

import android.content.Context;
import android.content.res.TypedArray;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.AttributeSet;
import android.util.TypedValue;
import android.view.View;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.recyclerview.widget.RecyclerView;
import androidx.viewpager2.widget.ViewPager2;

import xin.micro.blackboxa.R;

/**
 * 轻量级的 ViewPager2 圆点指示器。
 * <p>
 * 用于替代 com.tbuonomo:dotsindicator，只保留本项目用到的能力：绑定 ViewPager2、
 * 支持页面切换动画、支持通过属性配置圆点大小/间距/宽度系数/颜色。
 */
public class DotsIndicator extends View {

    private static final int DEFAULT_DOTS_COLOR = 0x66FFFFFF;
    private static final int DEFAULT_SELECTED_COLOR = Color.WHITE;

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF dotRect = new RectF();

    private final float dotSize;
    private final float dotSpacing;
    private final float cornerRadius;
    private final float widthFactor;
    private final boolean progressMode;
    private final int dotsColor;
    private final int selectedDotColor;

    private int count;
    private int current;
    private float offset;

    @Nullable
    private ViewPager2 viewPager;
    @Nullable
    private RecyclerView.Adapter<?> adapter;
    private boolean attached;

    private final ViewPager2.OnPageChangeCallback pageChangeCallback = new ViewPager2.OnPageChangeCallback() {
        @Override
        public void onPageScrolled(int position, float positionOffset, int positionOffsetPixels) {
            current = position;
            offset = positionOffset;
            invalidate();
        }

        @Override
        public void onPageSelected(int position) {
            current = position;
            offset = 0f;
            invalidate();
        }

        @Override
        public void onPageScrollStateChanged(int state) {
            if (state == ViewPager2.SCROLL_STATE_IDLE) {
                offset = 0f;
                invalidate();
            }
        }
    };

    private final RecyclerView.AdapterDataObserver adapterObserver = new RecyclerView.AdapterDataObserver() {
        @Override
        public void onChanged() {
            updateCount();
        }

        @Override
        public void onItemRangeChanged(int positionStart, int itemCount) {
            updateCount();
        }

        @Override
        public void onItemRangeChanged(int positionStart, int itemCount, @Nullable Object payload) {
            updateCount();
        }

        @Override
        public void onItemRangeInserted(int positionStart, int itemCount) {
            updateCount();
        }

        @Override
        public void onItemRangeRemoved(int positionStart, int itemCount) {
            updateCount();
        }

        @Override
        public void onItemRangeMoved(int fromPosition, int toPosition, int itemCount) {
            updateCount();
        }
    };

    public DotsIndicator(Context context) {
        this(context, null);
    }

    public DotsIndicator(Context context, @Nullable AttributeSet attrs) {
        this(context, attrs, 0);
    }

    public DotsIndicator(Context context, @Nullable AttributeSet attrs, int defStyleAttr) {
        super(context, attrs, defStyleAttr);

        float defaultSize = dp(8);
        float defaultSpacing = dp(4);
        float defaultCornerRadius = defaultSize / 2f;
        float defaultWidthFactor = 1f;
        boolean defaultProgressMode = false;
        int defaultDotsColor = DEFAULT_DOTS_COLOR;
        int defaultSelectedColor = DEFAULT_SELECTED_COLOR;

        float size = defaultSize;
        float spacing = defaultSpacing;
        float corner = defaultCornerRadius;
        float factor = defaultWidthFactor;
        boolean progress = defaultProgressMode;
        int color = defaultDotsColor;
        int selectedColor = defaultSelectedColor;

        if (attrs != null) {
            TypedArray a = context.obtainStyledAttributes(attrs, R.styleable.DotsIndicator, defStyleAttr, 0);
            try {
                size = a.getDimension(R.styleable.DotsIndicator_dotsSize, size);
                spacing = a.getDimension(R.styleable.DotsIndicator_dotsSpacing, spacing);
                corner = a.getDimension(R.styleable.DotsIndicator_dotsCornerRadius, corner);
                factor = a.getFloat(R.styleable.DotsIndicator_dotsWidthFactor, factor);
                progress = a.getBoolean(R.styleable.DotsIndicator_progressMode, progress);
                color = a.getColor(R.styleable.DotsIndicator_dotsColor, color);
                selectedColor = a.getColor(R.styleable.DotsIndicator_selectedDotColor, selectedColor);
            } finally {
                a.recycle();
            }
        }

        dotSize = size;
        dotSpacing = spacing;
        cornerRadius = corner;
        widthFactor = Math.max(1f, factor);
        progressMode = progress;
        dotsColor = color;
        selectedDotColor = selectedColor;
    }

    /**
     * 绑定要指示的 ViewPager2，会立即同步当前页码与页面数量。
     */
    public void setViewPager2(@Nullable ViewPager2 pager) {
        if (viewPager == pager) {
            return;
        }
        detach();
        viewPager = pager;
        attach();
    }

    @Nullable
    public ViewPager2 getViewPager2() {
        return viewPager;
    }

    private void attach() {
        if (attached || viewPager == null) {
            return;
        }
        attached = true;
        viewPager.registerOnPageChangeCallback(pageChangeCallback);
        current = viewPager.getCurrentItem();
        syncAdapter();
    }

    private void detach() {
        if (!attached) {
            return;
        }
        attached = false;
        if (viewPager != null) {
            viewPager.unregisterOnPageChangeCallback(pageChangeCallback);
        }
        if (adapter != null) {
            adapter.unregisterAdapterDataObserver(adapterObserver);
            adapter = null;
        }
    }

    private void syncAdapter() {
        RecyclerView.Adapter<?> newAdapter = viewPager == null ? null : viewPager.getAdapter();
        if (newAdapter != adapter) {
            if (adapter != null) {
                adapter.unregisterAdapterDataObserver(adapterObserver);
            }
            adapter = newAdapter;
            if (adapter != null && attached) {
                adapter.registerAdapterDataObserver(adapterObserver);
            }
        }
        updateCount();
    }

    private void updateCount() {
        int newCount = adapter == null ? 0 : adapter.getItemCount();
        if (newCount != count) {
            count = newCount;
            requestLayout();
        }
        if (count <= 0) {
            current = 0;
        } else if (current >= count) {
            current = count - 1;
        }
        invalidate();
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        attach();
    }

    @Override
    protected void onDetachedFromWindow() {
        detach();
        super.onDetachedFromWindow();
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        int desiredWidth = getPaddingLeft() + getPaddingRight() + (int) Math.ceil(contentWidth());
        int desiredHeight = getPaddingTop() + getPaddingBottom() + (int) Math.ceil(dotSize);
        setMeasuredDimension(
                resolveSize(desiredWidth, widthMeasureSpec),
                resolveSize(desiredHeight, heightMeasureSpec));
    }

    private float contentWidth() {
        if (count <= 0) {
            return 0f;
        }
        float width = count * dotSize + Math.max(0, count - 1) * dotSpacing;
        if (count > 1) {
            width += dotSize * (widthFactor - 1f);
        }
        return width;
    }

    @Override
    protected void onDraw(@NonNull Canvas canvas) {
        super.onDraw(canvas);
        if (count <= 0) {
            return;
        }

        float contentWidth = contentWidth();
        float left = getPaddingLeft()
                + (getWidth() - getPaddingLeft() - getPaddingRight() - contentWidth) / 2f;
        float top = getPaddingTop()
                + (getHeight() - getPaddingTop() - getPaddingBottom() - dotSize) / 2f;

        float x = left;
        for (int i = 0; i < count; i++) {
            float factor = dotFactor(i);
            float width = dotSize * factor;

            if (i == current) {
                paint.setColor(selectedDotColor);
            } else if (progressMode && i == current + 1) {
                paint.setColor(blend(dotsColor, selectedDotColor, offset));
            } else {
                paint.setColor(dotsColor);
            }

            float radius = Math.min(cornerRadius, Math.min(width, dotSize) / 2f);
            dotRect.set(x, top, x + width, top + dotSize);
            canvas.drawRoundRect(dotRect, radius, radius, paint);

            x += width + dotSpacing;
        }
    }

    private float dotFactor(int index) {
        if (count <= 1 || widthFactor <= 1f) {
            return 1f;
        }
        if (index == current) {
            return progressMode
                    ? 1f + (widthFactor - 1f) * (1f - clamp(offset))
                    : widthFactor;
        }
        if (progressMode && index == current + 1) {
            return 1f + (widthFactor - 1f) * clamp(offset);
        }
        return 1f;
    }

    private static float clamp(float value) {
        return Math.max(0f, Math.min(1f, value));
    }

    private static int blend(int from, int to, float fraction) {
        float t = clamp(fraction);
        int alpha = (int) (Color.alpha(from) + (Color.alpha(to) - Color.alpha(from)) * t);
        int red = (int) (Color.red(from) + (Color.red(to) - Color.red(from)) * t);
        int green = (int) (Color.green(from) + (Color.green(to) - Color.green(from)) * t);
        int blue = (int) (Color.blue(from) + (Color.blue(to) - Color.blue(from)) * t);
        return Color.argb(alpha, red, green, blue);
    }

    private float dp(float value) {
        return TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics());
    }
}
