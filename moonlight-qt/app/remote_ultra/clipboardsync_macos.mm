#include <QtGlobal>

#import <AppKit/AppKit.h>

qint64 clipboardChangeCount()
{
    return [[NSPasteboard generalPasteboard] changeCount];
}

// The convention of password managers, http://nspasteboard.org. Qt does not expose these types.
bool clipboardIsConcealed()
{
    NSArray* types = @[ @"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType" ];
    return [[NSPasteboard generalPasteboard] availableTypeFromArray:types] != nil;
}
