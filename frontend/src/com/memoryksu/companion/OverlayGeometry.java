package com.memoryksu.companion;

/** Pure safe-frame geometry. Desired coordinates are never replaced by passive fitting. */
final class OverlayGeometry {
    enum Dock { LEFT, RIGHT, TOP, BOTTOM }

    static final class Rect {
        int left;
        int top;
        int width;
        int height;

        private void set(int x, int y, int w, int h) {
            left = x;
            top = y;
            width = w;
            height = h;
        }
    }

    private static final Dock[] DOCK_ORDER = { Dock.RIGHT, Dock.LEFT, Dock.TOP, Dock.BOTTOM };
    private static final double DEFAULT_WIDTH = 320;
    private static final double DEFAULT_HEIGHT = 400;
    private static final double MIN_WIDTH = 260;
    private static final double MIN_HEIGHT = 280;
    private static final double MAX_WIDTH = 600;
    private static final double MAX_HEIGHT = 720;

    final Rect bubble = new Rect();
    final Rect content = new Rect();
    Dock effectiveDock = Dock.RIGHT;
    boolean contentVisible;

    private int viewportWidth = 1;
    private int viewportHeight = 1;
    private float density = 1;
    private int margin;
    private int bubbleSize = 1;
    private int gap = 8;
    private boolean initialized;
    private boolean expanded;
    private boolean messageVisible;
    private int messageHeight;
    private double desiredWidth = DEFAULT_WIDTH;
    private double desiredHeight = DEFAULT_HEIGHT;
    // Fractions of the bubble's available top-left travel, not viewport pixels.
    private double anchorX = 1;
    private double anchorY = 1;
    private Dock preferredDock = Dock.RIGHT;
    private double edgeFraction = .5;

    // A gesture starts with the first slop-exceeding delta supplied by the view.
    private boolean bubbleDragging;
    private boolean dragExpanded;
    private double savedAnchorX;
    private double savedAnchorY;
    private Dock savedDock;
    private Dock savedEffectiveDock;
    private double savedEdgeFraction;
    private Dock dragDock;
    private double dragFraction;
    private double dragCenterX;
    private double dragCenterY;
    private int dragLeft;
    private int dragTop;
    private int dragWidth;
    private int dragHeight;

    OverlayGeometry() {
        recompute();
    }

    void setViewport(int widthPx, int heightPx, float newDensity) {
        viewportWidth = Math.max(1, widthPx);
        viewportHeight = Math.max(1, heightPx);
        density = newDensity > 0 && !Float.isInfinite(newDensity) ? newDensity : 1;
        fitMetrics();
        if (!initialized && widthPx > 0 && heightPx > 0) {
            // Match the former RIGHT|BOTTOM window's 12dp / 100dp bubble placement.
            anchorX = 1;
            anchorY = fraction(viewportHeight - (double) px(100) - bubbleSize,
                margin, viewportHeight - 2 * margin - bubbleSize);
            initialized = true;
        }
        recompute();
    }

    void setContent(boolean nextExpanded, boolean nextMessageVisible, int messageHeightPx) {
        if (expanded && !nextExpanded) {
            // Collapse is deliberate: remember the effective bubble, not an off-screen desire.
            rememberBubble(bubble.left, bubble.top);
        }
        expanded = nextExpanded;
        messageVisible = nextMessageVisible;
        messageHeight = Math.max(0, messageHeightPx);
        recompute();
    }

    void dragPanel(int dxPx, int dyPx) {
        rememberBubble((double) bubble.left + dxPx, (double) bubble.top + dyPx);
        recompute();
    }

    void dragBubble(int dxPx, int dyPx) {
        if (!bubbleDragging) {
            bubbleDragging = true;
            dragExpanded = expanded && contentVisible;
            savedAnchorX = anchorX;
            savedAnchorY = anchorY;
            savedDock = preferredDock;
            savedEffectiveDock = effectiveDock;
            savedEdgeFraction = edgeFraction;
            dragDock = effectiveDock;
            dragFraction = edgeFraction;
            dragCenterX = bubble.left + bubble.width / 2.0;
            dragCenterY = bubble.top + bubble.height / 2.0;
            // Project against the original panel, so previews cannot move the target edge.
            dragLeft = content.left;
            dragTop = content.top;
            dragWidth = content.width;
            dragHeight = content.height;
        }
        dragCenterX += dxPx;
        dragCenterY += dyPx;
        if (!dragExpanded) {
            rememberBubble(dragCenterX - bubbleSize / 2.0, dragCenterY - bubbleSize / 2.0);
        } else {
            Dock nearest = dragDock;
            double best = edgeDistanceSquared(nearest);
            for (Dock dock : DOCK_ORDER) {
                double distance = edgeDistanceSquared(dock);
                if (distance < best) {
                    nearest = dock;
                    best = distance;
                }
            }
            dragDock = nearest;
            if (horizontalLane(nearest)) {
                dragFraction = unit((dragCenterY - dragTop) / dragHeight);
                double centerX = nearest == Dock.LEFT
                    ? dragLeft - gap - bubbleSize / 2.0
                    : (double) dragLeft + dragWidth + gap + bubbleSize / 2.0;
                rememberBubble(centerX - bubbleSize / 2.0,
                    dragTop + edgeOffset(dragHeight, dragFraction) - bubbleSize / 2.0);
            } else {
                dragFraction = unit((dragCenterX - dragLeft) / dragWidth);
                double centerY = nearest == Dock.TOP
                    ? dragTop - gap - bubbleSize / 2.0
                    : (double) dragTop + dragHeight + gap + bubbleSize / 2.0;
                rememberBubble(dragLeft + edgeOffset(dragWidth, dragFraction) - bubbleSize / 2.0,
                    centerY - bubbleSize / 2.0);
            }
        }
        recompute();
    }

    void finishBubbleDrag(boolean cancelled) {
        if (!bubbleDragging) return;
        if (cancelled) {
            anchorX = savedAnchorX;
            anchorY = savedAnchorY;
            preferredDock = savedDock;
            effectiveDock = savedEffectiveDock;
            edgeFraction = savedEdgeFraction;
        } else if (dragExpanded) {
            preferredDock = dragDock;
            edgeFraction = dragFraction;
        }
        bubbleDragging = false;
        recompute();
    }

    void resizePanel(int dwPx, int dhPx) {
        int left = content.left;
        int top = content.top;
        boolean anchorPanel = contentVisible && expanded;
        desiredWidth = clamp(desiredWidth + dwPx / (double) density, MIN_WIDTH, MAX_WIDTH);
        desiredHeight = clamp(desiredHeight + dhPx / (double) density, MIN_HEIGHT, MAX_HEIGHT);
        recompute();
        if (anchorPanel && contentVisible) placePanelAt(left, top);
    }

    void resetPanelSize() {
        int left = content.left;
        int top = content.top;
        boolean anchorPanel = contentVisible && expanded;
        desiredWidth = DEFAULT_WIDTH;
        desiredHeight = DEFAULT_HEIGHT;
        recompute();
        if (anchorPanel && contentVisible) placePanelAt(left, top);
    }

    private void fitMetrics() {
        int shortest = Math.min(viewportWidth, viewportHeight);
        margin = Math.min(px(12), (shortest - 1) / 2);
        bubbleSize = Math.min(px(56), shortest - 2 * margin);
        gap = px(8);
    }

    private void recompute() {
        fitMetrics();
        int usableWidth = viewportWidth - 2 * margin;
        int usableHeight = viewportHeight - 2 * margin;
        int bubbleLeft = margin + (int) Math.round(anchorX * (usableWidth - bubbleSize));
        int bubbleTop = margin + (int) Math.round(anchorY * (usableHeight - bubbleSize));
        bubble.set(bubbleLeft, bubbleTop, bubbleSize, bubbleSize);
        content.set(margin, margin, 0, 0);
        contentVisible = false;
        if (!expanded && !messageVisible) return;

        int requestedWidth = px(expanded ? desiredWidth : DEFAULT_WIDTH);
        int requestedHeight = expanded ? px(desiredHeight)
            : Math.max(1, Math.min(messageHeight, px(210)));
        int minimumWidth = Math.min(requestedWidth, px(MIN_WIDTH));
        int minimumHeight = expanded ? px(MIN_HEIGHT) : requestedHeight;
        Dock preferred = bubbleDragging && dragExpanded ? dragDock : preferredDock;
        Dock chosen = preferred;
        if (!minimumFits(preferred, minimumWidth, minimumHeight, usableWidth, usableHeight)) {
            // Starting at the current side implements its tie priority without allocations.
            chosen = effectiveDock;
            long best = fittedArea(chosen, requestedWidth, requestedHeight, usableWidth, usableHeight);
            for (Dock dock : DOCK_ORDER) {
                long area = fittedArea(dock, requestedWidth, requestedHeight, usableWidth, usableHeight);
                if (area > best) {
                    chosen = dock;
                    best = area;
                }
            }
        }
        effectiveDock = chosen;
        int width = fittedWidth(chosen, requestedWidth, usableWidth);
        int height = fittedHeight(chosen, requestedHeight, usableHeight);
        if (width <= 0 || height <= 0) return;

        double along = bubbleDragging && dragExpanded ? dragFraction : edgeFraction;
        // Use wide intermediates: even a far-edge anchor must not overflow before fitting.
        long left;
        long top;
        switch (chosen) {
            case LEFT:
                left = (long) bubbleLeft + bubbleSize + gap;
                top = Math.round(bubbleTop + bubbleSize / 2.0 - edgeOffset(height, along));
                break;
            case TOP:
                left = Math.round(bubbleLeft + bubbleSize / 2.0 - edgeOffset(width, along));
                top = (long) bubbleTop + bubbleSize + gap;
                break;
            case BOTTOM:
                left = Math.round(bubbleLeft + bubbleSize / 2.0 - edgeOffset(width, along));
                top = (long) bubbleTop - gap - height;
                break;
            default:
                left = (long) bubbleLeft - gap - width;
                top = Math.round(bubbleTop + bubbleSize / 2.0 - edgeOffset(height, along));
                break;
        }
        long unionLeft = Math.min(left, bubbleLeft);
        long unionTop = Math.min(top, bubbleTop);
        long unionRight = Math.max(left + width, (long) bubbleLeft + bubbleSize);
        long unionBottom = Math.max(top + height, (long) bubbleTop + bubbleSize);
        long translateX = fitTranslation(unionLeft, unionRight, margin, viewportWidth - margin);
        long translateY = fitTranslation(unionTop, unionBottom, margin, viewportHeight - margin);
        bubble.set((int) (bubbleLeft + translateX), (int) (bubbleTop + translateY), bubbleSize, bubbleSize);
        content.set((int) (left + translateX), (int) (top + translateY), width, height);
        contentVisible = true;
    }

    private void placePanelAt(int left, int top) {
        double along = bubbleDragging && dragExpanded ? dragFraction : edgeFraction;
        switch (effectiveDock) {
            case LEFT:
                rememberBubble((double) left - gap - bubbleSize,
                    top + edgeOffset(content.height, along) - bubbleSize / 2.0);
                break;
            case TOP:
                rememberBubble(left + edgeOffset(content.width, along) - bubbleSize / 2.0,
                    (double) top - gap - bubbleSize);
                break;
            case BOTTOM:
                rememberBubble(left + edgeOffset(content.width, along) - bubbleSize / 2.0,
                    (double) top + content.height + gap);
                break;
            default:
                rememberBubble((double) left + content.width + gap,
                    top + edgeOffset(content.height, along) - bubbleSize / 2.0);
                break;
        }
        recompute();
    }

    private double edgeDistanceSquared(Dock dock) {
        double x;
        double y;
        if (horizontalLane(dock)) {
            x = dock == Dock.LEFT ? dragLeft - gap - bubbleSize / 2.0
                : (double) dragLeft + dragWidth + gap + bubbleSize / 2.0;
            y = dragTop + edgeOffset(dragHeight, unit((dragCenterY - dragTop) / dragHeight));
        } else {
            x = dragLeft + edgeOffset(dragWidth, unit((dragCenterX - dragLeft) / dragWidth));
            y = dock == Dock.TOP ? dragTop - gap - bubbleSize / 2.0
                : (double) dragTop + dragHeight + gap + bubbleSize / 2.0;
        }
        double dx = dragCenterX - x;
        double dy = dragCenterY - y;
        return dx * dx + dy * dy;
    }

    private boolean minimumFits(Dock dock, int width, int height, int usableWidth, int usableHeight) {
        return fittedWidth(dock, width, usableWidth) == width
            && fittedHeight(dock, height, usableHeight) == height;
    }

    private long fittedArea(Dock dock, int width, int height, int usableWidth, int usableHeight) {
        return (long) fittedWidth(dock, width, usableWidth)
            * fittedHeight(dock, height, usableHeight);
    }

    private int fittedWidth(Dock dock, int width, int usableWidth) {
        long room = (long) usableWidth - (horizontalLane(dock) ? (long) bubbleSize + gap : 0);
        return (int) Math.max(0, Math.min(width, room));
    }

    private int fittedHeight(Dock dock, int height, int usableHeight) {
        long room = (long) usableHeight - (horizontalLane(dock) ? 0 : (long) bubbleSize + gap);
        return (int) Math.max(0, Math.min(height, room));
    }

    private void rememberBubble(double left, double top) {
        anchorX = fraction(left, margin, viewportWidth - 2 * margin - bubbleSize);
        anchorY = fraction(top, margin, viewportHeight - 2 * margin - bubbleSize);
    }

    private int px(double dp) {
        return Math.max(1, (int) Math.min(Integer.MAX_VALUE, Math.round(dp * density)));
    }

    private static boolean horizontalLane(Dock dock) {
        return dock == Dock.LEFT || dock == Dock.RIGHT;
    }

    // Keep the bubble inside the edge's cross-axis span; short content centers it.
    // The desired fraction is retained even when its effective center is clipped.
    private double edgeOffset(int length, double along) {
        double center = length < bubbleSize ? length / 2.0
            : clamp(along * length, bubbleSize / 2.0, length - bubbleSize / 2.0);
        // Quantize the relative bubble top-left once, not its center and the panel
        // origin independently. Two half-pixel roundings otherwise move the panel
        // by a pixel on every odd-sized incremental resize.
        return bubbleSize / 2.0 + Math.round(center - bubbleSize / 2.0);
    }

    private static long fitTranslation(long start, long end, int low, int high) {
        if (start < low) return low - start;
        if (end > high) return high - end;
        return 0;
    }

    private static double fraction(double position, int low, int travel) {
        return travel > 0 ? unit((position - low) / travel) : 0;
    }

    private static double unit(double value) {
        return clamp(value, 0, 1);
    }

    private static double clamp(double value, double low, double high) {
        return Math.max(low, Math.min(high, value));
    }
}
