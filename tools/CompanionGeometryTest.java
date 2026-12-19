package com.memoryksu.companion;

/** Host-only assertions; compile with OverlayGeometry, then run this main class. */
public final class CompanionGeometryTest {
    private static int assertions;

    public static void main(String[] args) {
        defaultsAndSizing();
        docksAndCorners();
        rotationAndTemporaryConstraints();
        collapsedAndMessages();
        dragTiesAndCancellation();
        tinyAndInvalidViewports();
        System.out.println("Companion geometry: " + assertions + " assertions passed");
    }

    private static void defaultsAndSizing() {
        OverlayGeometry g = geometry(1000, 1000);
        same(g.bubble.left, 932, "initial bubble right offset");
        same(g.bubble.top, 844, "initial bubble bottom offset");
        check(!g.contentVisible, "initial state is bubble-only");
        g.setContent(true, false, 0);
        size(g, 320, 400, "default dp size");
        check(g.effectiveDock == OverlayGeometry.Dock.RIGHT, "default dock is right");
        bounds(g, 1000, 1000);
        g.dragPanel(-400, -300);
        int left = g.content.left;
        int top = g.content.top;
        g.resizePanel(32, 32);
        size(g, 352, 432, "resize grows both axes");
        same(g.content.left, left, "resize holds panel left when space permits");
        same(g.content.top, top, "resize holds panel top when space permits");
        g.resizePanel(-32, -32);
        size(g, 320, 400, "resize shrinks both axes");
        same(g.content.left, left, "shrinking holds left");
        same(g.content.top, top, "shrinking holds top");
        for (int delta : new int[]{1, -1}) for (int i = 0; i < 39; ++i) {
            g.resizePanel(delta, delta);
            same(g.content.left, left, "incremental odd-width resize retains left");
            same(g.content.top, top, "incremental odd-height resize retains top");
        }
        size(g, 320, 400, "incremental resize round trip retains size");

        OverlayGeometry oddBubble = new OverlayGeometry();
        oddBubble.setViewport(2400, 2400, 2.625f);
        oddBubble.setContent(true, false, 0);
        oddBubble.dragPanel(-500, -600);
        int oddLeft = oddBubble.content.left, oddTop = oddBubble.content.top;
        for (int delta : new int[]{1, -1}) for (int i = 0; i < 70; ++i) {
            oddBubble.resizePanel(delta, delta);
            same(oddBubble.content.left, oddLeft, "odd-pixel bubble retains resize left");
            same(oddBubble.content.top, oddTop, "odd-pixel bubble retains resize top");
        }

        for (int i = 0; i < 40; ++i) g.resizePanel(-32, -32);
        size(g, 260, 280, "minimum requested size");
        g.resizePanel(Integer.MIN_VALUE, Integer.MIN_VALUE);
        size(g, 260, 280, "negative extreme clamps at minimum");
        for (int i = 0; i < 40; ++i) g.resizePanel(32, 32);
        size(g, 600, 720, "maximum requested size");
        g.resizePanel(Integer.MAX_VALUE, Integer.MAX_VALUE);
        size(g, 600, 720, "positive extreme clamps at maximum");
        bounds(g, 1000, 1000);
        g.resetPanelSize();
        size(g, 320, 400, "tap reset restores default size");

        OverlayGeometry scaled = new OverlayGeometry();
        scaled.setViewport(2000, 2000, 2);
        scaled.setContent(true, false, 0);
        size(scaled, 640, 800, "default size follows density");
        same(scaled.bubble.width, 112, "bubble follows density");
        scaled.resizePanel(64, 64);
        size(scaled, 704, 864, "pixel resize converts to desired dp");
        scaled.setViewport(1000, 1000, 1);
        size(scaled, 352, 432, "density changes retain desired dp size");
        bounds(scaled, 1000, 1000);

        OverlayGeometry.Rect bubble = g.bubble;
        OverlayGeometry.Rect content = g.content;
        g.setViewport(760, 360, 1);
        g.setContent(true, true, 200);
        g.dragPanel(4, -4);
        check(g.bubble == bubble && g.content == content, "output rectangles are reused");
    }

    private static void docksAndCorners() {
        for (OverlayGeometry.Dock dock : OverlayGeometry.Dock.values()) {
            OverlayGeometry g = geometry(1000, 1000);
            g.setContent(true, false, 0);
            dock(g, dock);
            check(g.effectiveDock == dock, "requested dock " + dock);
            size(g, 320, 400, "docking retains requested size");
            bounds(g, 1000, 1000);
            separatedOnDock(g);
            int[][] corners = {
                { Integer.MIN_VALUE, Integer.MIN_VALUE },
                { Integer.MAX_VALUE, Integer.MIN_VALUE },
                { Integer.MAX_VALUE, Integer.MAX_VALUE },
                { Integer.MIN_VALUE, Integer.MAX_VALUE }
            };
            for (int[] corner : corners) {
                g.dragPanel(corner[0], corner[1]);
                bounds(g, 1000, 1000);
                separatedOnDock(g);
                int[] beforeCollapse = rect(g.bubble);
                g.setContent(false, false, 0);
                equalRect(g.bubble, beforeCollapse, 0, "collapse retains effective bubble at corner");
                g.setContent(false, true, 40);
                bounds(g, 1000, 1000);
                same(g.content.height, 40, "each dock keeps short message height");
                separatedOnDock(g);
                g.setContent(false, false, 0);
                equalRect(g.bubble, beforeCollapse, 0, "message at corner retains collapsed anchor");
                g.setContent(true, false, 0);
                bounds(g, 1000, 1000);
                separatedOnDock(g);
            }
        }

        // The narrow portrait minimum must still allow the side bubble lane.
        OverlayGeometry portrait = geometry(360, 760);
        portrait.setContent(true, false, 0);
        size(portrait, 272, 400, "portrait default fits after reserving side lane");
        check(portrait.effectiveDock == OverlayGeometry.Dock.RIGHT, "portrait keeps preferred dock");
        bounds(portrait, 360, 760);
        portrait.resizePanel(-1000, -1000);
        size(portrait, 260, 280, "portrait supports minimum resize");
        portrait.setViewport(760, 360, 1);
        bounds(portrait, 760, 360);
        size(portrait, 260, 280, "landscape supports minimum resize");

        // When the preferred side cannot fit minimums, the greatest fitted area wins.
        OverlayGeometry constrained = geometry(300, 500);
        constrained.setContent(true, false, 0);
        check(constrained.effectiveDock == OverlayGeometry.Dock.TOP,
            "equal top/bottom fallback uses documented fixed order after side area loses");
        size(constrained, 276, 400, "fallback reserves vertical bubble lane");
        constrained.setViewport(1000, 1000, 1);
        check(constrained.effectiveDock == OverlayGeometry.Dock.RIGHT,
            "temporary fallback does not overwrite preferred dock");
    }

    private static void rotationAndTemporaryConstraints() {
        for (OverlayGeometry.Dock dock : OverlayGeometry.Dock.values()) {
            OverlayGeometry g = geometry(1000, 1000);
            g.setContent(true, false, 0);
            dock(g, dock);
            g.setViewport(360, 760, 1);
            g.dragPanel(-37, -71);
            int[] bubble = rect(g.bubble);
            int[] content = rect(g.content);
            OverlayGeometry.Dock fittedDock = g.effectiveDock;
            for (int i = 0; i < 8; ++i) {
                g.setViewport(760, 360, 1);
                bounds(g, 760, 360);
                // Repeated renders/message updates are passive, not geometry resets.
                g.setContent(true, true, 900);
                g.setContent(true, false, 0);
                g.setViewport(360, 760, 1);
                bounds(g, 360, 760);
                equalRect(g.bubble, bubble, 1, "rotation restores bubble");
                equalRect(g.content, content, 1, "rotation restores content");
                check(g.effectiveDock == fittedDock, "rotation restores effective dock");
            }
            g.setViewport(1, 1, 1);
            check(!g.contentVisible, "one-pixel viewport temporarily hides panel");
            bounds(g, 1, 1);
            g.setViewport(360, 760, 1);
            equalRect(g.bubble, bubble, 1, "small viewport retains desired anchor");
            equalRect(g.content, content, 1, "small viewport retains desired size");
        }

        OverlayGeometry large = geometry(1200, 1200);
        large.setContent(true, false, 0);
        large.resizePanel(280, 320);
        size(large, 600, 720, "large desired panel before constraints");
        int[] bubble = rect(large.bubble);
        int[] content = rect(large.content);
        large.setViewport(180, 160, 1);
        bounds(large, 180, 160);
        large.setViewport(1200, 1200, 1);
        size(large, 600, 720, "small viewport does not permanently shrink size");
        equalRect(large.bubble, bubble, 1, "restoring large viewport restores bubble");
        equalRect(large.content, content, 1, "restoring large viewport restores panel");
    }

    private static void collapsedAndMessages() {
        OverlayGeometry g = geometry(360, 760);
        g.setContent(true, false, 0);
        int[] expandedBubble = rect(g.bubble);
        g.setContent(false, false, 0);
        check(!g.contentVisible, "collapsed without message hides content");
        equalRect(g.bubble, expandedBubble, 0, "collapse has no bubble jump");
        g.dragBubble(Integer.MIN_VALUE, Integer.MIN_VALUE);
        g.finishBubbleDrag(false);
        same(g.bubble.left, 12, "collapsed bubble reaches left margin");
        same(g.bubble.top, 12, "collapsed bubble reaches top margin");
        bounds(g, 360, 760);
        g.dragBubble(Integer.MAX_VALUE, Integer.MAX_VALUE);
        g.finishBubbleDrag(false);
        same(g.bubble.left, 292, "collapsed bubble reaches right margin");
        same(g.bubble.top, 692, "collapsed bubble reaches bottom margin");
        int[] collapsedAnchor = rect(g.bubble);
        g.setContent(false, true, 40);
        check(g.contentVisible, "message-only content is visible");
        size(g, 272, 40, "short message does not inherit panel minimum height");
        bounds(g, 360, 760);
        g.setContent(false, true, 500);
        size(g, 272, 210, "message height is capped at 210dp");
        bounds(g, 360, 760);
        g.setContent(false, true, 0);
        same(g.content.height, 1, "unmeasured visible message stays positive");
        bounds(g, 360, 760);
        g.setContent(false, false, 0);
        equalRect(g.bubble, collapsedAnchor, 0, "message fitting does not overwrite collapsed anchor");
        int[] bubble = rect(g.bubble);
        for (int i = 0; i < 5; ++i) {
            g.setViewport(760, 360, 1);
            bounds(g, 760, 360);
            g.setViewport(360, 760, 1);
            equalRect(g.bubble, bubble, 1, "collapsed rotation is reversible");
        }
        g.setContent(true, false, 0);
        size(g, 272, 400, "reopening retains desired panel size");
        bounds(g, 360, 760);
        int[] panel = rect(g.content);
        bubble = rect(g.bubble);
        g.setContent(true, true, 900);
        equalRect(g.content, panel, 0, "expanded banner does not resize panel");
        equalRect(g.bubble, bubble, 0, "expanded banner does not move bubble");
    }

    private static void dragTiesAndCancellation() {
        OverlayGeometry g = geometry(1200, 1200);
        g.setContent(true, false, 0);
        g.resizePanel(0, -80); // A square panel makes the corner tie explicit.
        for (OverlayGeometry.Dock current : new OverlayGeometry.Dock[] {
                OverlayGeometry.Dock.RIGHT, OverlayGeometry.Dock.TOP }) {
            dock(g, current);
            double x = g.content.left + g.content.width + 36 + 40;
            double y = g.content.top - 36 - 40;
            dragCenterTo(g, x, y);
            check(g.effectiveDock == current, "equidistant corner retains current side");
            g.finishBubbleDrag(false);
            check(g.effectiveDock == current, "tie release retains current side");
            bounds(g, 1200, 1200);
        }
        int[] bubble = rect(g.bubble);
        int[] panel = rect(g.content);
        OverlayGeometry.Dock before = g.effectiveDock;
        dragCenterTo(g, g.content.left - 100, g.content.top + g.content.height / 2.0);
        check(g.effectiveDock == OverlayGeometry.Dock.LEFT, "expanded preview follows nearest edge");
        g.finishBubbleDrag(true);
        check(g.effectiveDock == before, "cancel restores dock");
        equalRect(g.bubble, bubble, 0, "cancel restores bubble");
        equalRect(g.content, panel, 0, "cancel restores panel");
        g.setViewport(760, 360, 1);
        g.setViewport(1200, 1200, 1);
        equalRect(g.bubble, bubble, 1, "cancel restores desired anchor, not just output");
        equalRect(g.content, panel, 1, "cancel restores desired edge fraction");

        // Deliberately commit an endpoint fraction; cross-axis fitting must remain bounded.
        dragCenterTo(g, g.content.left - 36, g.content.top - 20);
        g.finishBubbleDrag(false);
        bounds(g, 1200, 1200);
        g.setViewport(760, 360, 1);
        bounds(g, 760, 360);
        g.setContent(false, false, 0);
        bubble = rect(g.bubble);
        g.dragBubble(200, -200);
        g.dragBubble(-10, 4);
        g.finishBubbleDrag(true);
        equalRect(g.bubble, bubble, 0, "collapsed cancel restores anchor");
        g.finishBubbleDrag(true);
        equalRect(g.bubble, bubble, 0, "ending no gesture is inert");
    }

    private static void tinyAndInvalidViewports() {
        int[][] dimensions = {
            { 0, 0 }, { -10, -20 }, { 1, 1 }, { 1, 800 }, { 800, 1 },
            { 2, 2 }, { 25, 30 }, { 56, 56 }, { 80, 80 }, { 81, 81 },
            { 82, 82 }, { 88, 88 }, { 89, 89 }, { 90, 150 }, { 150, 90 },
            { 360, 760 }, { 760, 360 }
        };
        for (int[] dimension : dimensions) {
            OverlayGeometry g = geometry(dimension[0], dimension[1]);
            g.setContent(true, false, 0);
            bounds(g, dimension[0], dimension[1]);
            if (dimension[0] == dimension[1] && dimension[0] <= 88)
                check(!g.contentVisible, "insufficient lane uses bubble-only fallback");
            g.dragPanel(Integer.MAX_VALUE, Integer.MIN_VALUE);
            bounds(g, dimension[0], dimension[1]);
            g.dragBubble(Integer.MIN_VALUE, Integer.MAX_VALUE);
            bounds(g, dimension[0], dimension[1]);
            g.finishBubbleDrag(false);
            bounds(g, dimension[0], dimension[1]);
            g.resizePanel(Integer.MAX_VALUE, Integer.MAX_VALUE);
            bounds(g, dimension[0], dimension[1]);
            g.setContent(false, true, 500);
            bounds(g, dimension[0], dimension[1]);
            g.setContent(false, false, 0);
            check(!g.contentVisible, "tiny collapsed state hides content");
            bounds(g, dimension[0], dimension[1]);
        }

        // Small but positive content may be shorter/narrower than the bubble itself.
        OverlayGeometry tiny = geometry(89, 89);
        tiny.setContent(true, false, 0);
        check(tiny.contentVisible, "positive one-pixel side lane is usable");
        bounds(tiny, 89, 89);
        tiny.setViewport(360, 760, 1);
        size(tiny, 272, 400, "tiny initial viewport does not shrink desired size");
        tiny.setViewport(360, 760, 0);
        bounds(tiny, 360, 760);
        tiny.setViewport(360, 760, Float.NaN);
        bounds(tiny, 360, 760);
        tiny.setViewport(360, 760, Float.POSITIVE_INFINITY);
        bounds(tiny, 360, 760);
    }

    private static OverlayGeometry geometry(int width, int height) {
        OverlayGeometry g = new OverlayGeometry();
        g.setViewport(width, height, 1);
        return g;
    }

    private static void dock(OverlayGeometry g, OverlayGeometry.Dock dock) {
        double x = g.content.left + g.content.width / 2.0;
        double y = g.content.top + g.content.height / 2.0;
        switch (dock) {
            case LEFT: x = g.content.left - 8 - g.bubble.width / 2.0; break;
            case RIGHT: x = g.content.left + g.content.width + 8 + g.bubble.width / 2.0; break;
            case TOP: y = g.content.top - 8 - g.bubble.height / 2.0; break;
            case BOTTOM: y = g.content.top + g.content.height + 8 + g.bubble.height / 2.0; break;
        }
        dragCenterTo(g, x, y);
        g.finishBubbleDrag(false);
    }

    private static void dragCenterTo(OverlayGeometry g, double x, double y) {
        g.dragBubble((int) Math.round(x - g.bubble.left - g.bubble.width / 2.0),
            (int) Math.round(y - g.bubble.top - g.bubble.height / 2.0));
    }

    private static void separatedOnDock(OverlayGeometry g) {
        switch (g.effectiveDock) {
            case LEFT:
                same(g.content.left - g.bubble.left - g.bubble.width, 8, "left gap");
                break;
            case RIGHT:
                same(g.bubble.left - g.content.left - g.content.width, 8, "right gap");
                break;
            case TOP:
                same(g.content.top - g.bubble.top - g.bubble.height, 8, "top gap");
                break;
            case BOTTOM:
                same(g.bubble.top - g.content.top - g.content.height, 8, "bottom gap");
                break;
        }
    }

    private static void bounds(OverlayGeometry g, int width, int height) {
        width = Math.max(1, width);
        height = Math.max(1, height);
        boundedRect(g.bubble, width, height, "bubble");
        check(g.bubble.width > 0 && g.bubble.height > 0, "bubble stays positive");
        boundedRect(g.content, width, height, "content");
        if (g.contentVisible) {
            check(g.content.width > 0 && g.content.height > 0, "visible content stays positive");
            check(g.bubble.left + g.bubble.width <= g.content.left
                || g.content.left + g.content.width <= g.bubble.left
                || g.bubble.top + g.bubble.height <= g.content.top
                || g.content.top + g.content.height <= g.bubble.top,
                "content and bubble do not intersect");
        } else {
            check(g.content.width == 0 && g.content.height == 0, "hidden content has empty bounds");
        }
    }

    private static void boundedRect(OverlayGeometry.Rect r, int width, int height, String name) {
        check(r.left >= 0 && r.top >= 0 && r.width >= 0 && r.height >= 0,
            name + " has nonnegative bounds");
        check((long) r.left + r.width <= width && (long) r.top + r.height <= height,
            name + " fits viewport");
        int margin = Math.min(12, (Math.min(width, height) - 1) / 2);
        check(r.left >= margin && r.top >= margin
            && (long) r.left + r.width <= width - margin
            && (long) r.top + r.height <= height - margin,
            name + " respects fitted safe-edge margins");
    }

    private static int[] rect(OverlayGeometry.Rect r) {
        return new int[] { r.left, r.top, r.width, r.height };
    }

    private static void equalRect(OverlayGeometry.Rect actual, int[] expected, int tolerance, String message) {
        check(Math.abs((long) actual.left - expected[0]) <= tolerance
            && Math.abs((long) actual.top - expected[1]) <= tolerance
            && Math.abs((long) actual.width - expected[2]) <= tolerance
            && Math.abs((long) actual.height - expected[3]) <= tolerance, message);
    }

    private static void size(OverlayGeometry g, int width, int height, String message) {
        check(g.contentVisible, message + " is visible");
        check(g.content.width == width && g.content.height == height,
            message + ": expected " + width + "x" + height + ", got "
                + g.content.width + "x" + g.content.height);
    }

    private static void same(int actual, int expected, String message) {
        check(actual == expected, message + ": expected " + expected + ", got " + actual);
    }

    private static void check(boolean value, String message) {
        ++assertions;
        if (!value) throw new AssertionError(message);
    }
}
