package com.limelight.remote_ultra;

/** Which part of the picture is on screen, and where on it the pointer is. Screen positions are in the container's pixels, positions on the picture go from 0 to 1. */
class Viewport {
    static final float MAX_SCALE = 5;
    /** The share of the visible part, around its middle, that the pointer moves in before the view follows. */
    private static final float FOLLOW_AREA = 0.7f;

    private final float maxScale;
    private float containerWidth = 1, containerHeight = 1;
    private float left, top;
    float width = 1, height = 1;

    float scale = 1;
    private float centerX = 0.5f, centerY = 0.5f;
    float pointerX = 0.5f, pointerY = 0.5f;

    Viewport(float maxScale) {
        this.maxScale = maxScale;
    }

    /** The picture without zoom, centered in its container. Keeps the zoom and what it shows. */
    void layout(float containerWidth, float containerHeight, float left, float top, float width, float height) {
        if (containerWidth <= 0 || containerHeight <= 0 || width <= 0 || height <= 0) {
            return;
        }
        this.containerWidth = containerWidth;
        this.containerHeight = containerHeight;
        this.left = left;
        this.top = top;
        this.width = width;
        this.height = height;
        showAround(centerX, centerY);
    }

    boolean isZoomed() {
        return scale > 1;
    }

    void reset() {
        scale = 1;
        showAround(0.5f, 0.5f);
    }

    /** Where the zoomed picture's left edge is. */
    float x() {
        return edge(containerWidth, left, width, centerX);
    }

    float y() {
        return edge(containerHeight, top, height, centerY);
    }

    float toPictureX(float x) {
        return (x - x()) / (width * scale);
    }

    float toPictureY(float y) {
        return (y - y()) / (height * scale);
    }

    /** What was at one place on the screen moves to another, and the picture grows around it. */
    void zoom(float factor, float fromX, float fromY, float toX, float toY) {
        float pictureX = toPictureX(fromX), pictureY = toPictureY(fromY);
        scale = clamp(scale * factor, 1, maxScale);
        showAround(pictureX + (containerWidth / 2 - toX) / (width * scale),
                pictureY + (containerHeight / 2 - toY) / (height * scale));
    }

    void movePointer(float dx, float dy) {
        pointerX = clamp(pointerX + dx, 0, 1);
        pointerY = clamp(pointerY + dy, 0, 1);
        float reachX = reach(containerWidth, width), reachY = reach(containerHeight, height);
        showAround(clamp(centerX, pointerX - reachX, pointerX + reachX), clamp(centerY, pointerY - reachY, pointerY + reachY));
    }

    /** The view stays, a pointer outside it comes in. */
    void bringPointerIntoView() {
        pointerX = intoView(pointerX, centerX, toPictureX(0), toPictureX(containerWidth), reach(containerWidth, width));
        pointerY = intoView(pointerY, centerY, toPictureY(0), toPictureY(containerHeight), reach(containerHeight, height));
    }

    private static float intoView(float pointer, float center, float first, float last, float reach) {
        return pointer >= first && pointer <= last ? pointer : clamp(pointer, center - reach, center + reach);
    }

    private float reach(float container, float size) {
        return FOLLOW_AREA * container / (2 * size * scale);
    }

    private void showAround(float x, float y) {
        centerX = x;
        centerY = y;
        // Back from the edges, or a view pushed past one would first have to come back all the way
        centerX = toPictureX(containerWidth / 2);
        centerY = toPictureY(containerHeight / 2);
    }

    private float edge(float container, float start, float size, float center) {
        float scaled = size * scale;
        if (scaled <= container) {
            return start - (scaled - size) / 2;
        }
        return clamp(container / 2 - center * scaled, container - scaled, 0);
    }

    static float clamp(float value, float min, float max) {
        return Math.max(min, Math.min(max, value));
    }
}
