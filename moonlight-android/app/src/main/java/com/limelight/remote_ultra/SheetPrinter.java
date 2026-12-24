package com.limelight.remote_ultra;

import android.content.Context;
import android.graphics.Rect;
import android.graphics.pdf.PdfDocument;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.print.PageRange;
import android.print.PrintAttributes;
import android.print.PrintDocumentAdapter;
import android.print.PrintDocumentInfo;
import android.print.pdf.PrintedPdfDocument;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;

import java.io.FileOutputStream;
import java.io.IOException;

/** One page of text, for Android's print dialog. */
final class SheetPrinter extends PrintDocumentAdapter {
    private final Context context;
    private final String name;
    private final String text;
    private PrintAttributes paper;

    SheetPrinter(Context context, String name, String text) {
        this.context = context;
        this.name = name;
        this.text = text;
    }

    @Override
    public void onLayout(PrintAttributes before, PrintAttributes now, CancellationSignal cancelled, LayoutResultCallback done, Bundle extras) {
        paper = now;
        done.onLayoutFinished(new PrintDocumentInfo.Builder(name).setContentType(PrintDocumentInfo.CONTENT_TYPE_DOCUMENT).setPageCount(1).build(), !now.equals(before));
    }

    @Override
    public void onWrite(PageRange[] pages, ParcelFileDescriptor to, CancellationSignal cancelled, WriteResultCallback done) {
        PrintedPdfDocument document = new PrintedPdfDocument(context, paper);
        try {
            PdfDocument.Page page = document.startPage(0);
            Rect space = page.getInfo().getContentRect();
            TextPaint paint = new TextPaint();
            StaticLayout layout;
            int size = 16; // points
            do {
                paint.setTextSize(size);
                layout = new StaticLayout(text, paint, space.width(), Layout.Alignment.ALIGN_NORMAL, 1.2f, 0, false);
            } while (layout.getHeight() > space.height() && --size > 4); // small paper
            layout.draw(page.getCanvas());
            document.finishPage(page);
            document.writeTo(new FileOutputStream(to.getFileDescriptor()));
            done.onWriteFinished(new PageRange[] {PageRange.ALL_PAGES});
        } catch (IOException e) {
            done.onWriteFailed(null);
        } finally {
            document.close();
        }
    }
}
