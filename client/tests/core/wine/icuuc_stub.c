#include <stddef.h>
#include <stdint.h>

typedef int UErrorCode;
typedef struct UConverter UConverter;
typedef uint16_t UChar;

#define ICU_STUB_EXPORT __declspec(dllexport)

static void fail(UErrorCode* status) {
    if (status != NULL && *status <= 0) {
        *status = 4;
    }
}

ICU_STUB_EXPORT UConverter* ucnv_open(const char* name, UErrorCode* status) {
    (void) name;
    fail(status);
    return NULL;
}

ICU_STUB_EXPORT void ucnv_close(UConverter* converter) { (void) converter; }

ICU_STUB_EXPORT void UCNV_FROM_U_CALLBACK_SUBSTITUTE(void) {}

ICU_STUB_EXPORT void UCNV_TO_U_CALLBACK_SUBSTITUTE(void) {}

ICU_STUB_EXPORT void ucnv_reset(UConverter* converter) { (void) converter; }

ICU_STUB_EXPORT int8_t ucnv_getMaxCharSize(const UConverter* converter) {
    (void) converter;
    return 1;
}

ICU_STUB_EXPORT const char* ucnv_getName(const UConverter* converter, UErrorCode* status) {
    (void) converter;
    fail(status);
    return NULL;
}

ICU_STUB_EXPORT void ucnv_getToUCallBack(const UConverter* converter, void** action, const void** context) {
    (void) converter;
    if (action != NULL) {
        *action = NULL;
    }
    if (context != NULL) {
        *context = NULL;
    }
}

ICU_STUB_EXPORT void ucnv_getFromUCallBack(const UConverter* converter, void** action, const void** context) {
    ucnv_getToUCallBack(converter, action, context);
}

ICU_STUB_EXPORT void ucnv_setToUCallBack(UConverter* converter,
                                         void* action,
                                         const void* context,
                                         void** old_action,
                                         const void** old_context,
                                         UErrorCode* status) {
    (void) converter;
    (void) action;
    (void) context;
    (void) old_action;
    (void) old_context;
    fail(status);
}

ICU_STUB_EXPORT void ucnv_setFromUCallBack(UConverter* converter,
                                           void* action,
                                           const void* context,
                                           void** old_action,
                                           const void** old_context,
                                           UErrorCode* status) {
    ucnv_setToUCallBack(converter, action, context, old_action, old_context, status);
}

ICU_STUB_EXPORT void
ucnv_cbToUWriteUChars(void* args, const UChar* source, int32_t length, int32_t offset_index, UErrorCode* status) {
    (void) args;
    (void) source;
    (void) length;
    (void) offset_index;
    fail(status);
}

ICU_STUB_EXPORT void ucnv_cbFromUWriteUChars(void* args,
                                             const UChar** source,
                                             const UChar* source_limit,
                                             int32_t offset_index,
                                             UErrorCode* status) {
    (void) args;
    (void) source;
    (void) source_limit;
    (void) offset_index;
    fail(status);
}

ICU_STUB_EXPORT void ucnv_toUnicode(UConverter* converter,
                                    UChar** target,
                                    const UChar* target_limit,
                                    const char** source,
                                    const char* source_limit,
                                    int32_t* offsets,
                                    int8_t flush,
                                    UErrorCode* status) {
    (void) converter;
    (void) target;
    (void) target_limit;
    (void) source;
    (void) source_limit;
    (void) offsets;
    (void) flush;
    fail(status);
}

ICU_STUB_EXPORT void ucnv_fromUnicode(UConverter* converter,
                                      char** target,
                                      const char* target_limit,
                                      const UChar** source,
                                      const UChar* source_limit,
                                      int32_t* offsets,
                                      int8_t flush,
                                      UErrorCode* status) {
    (void) converter;
    (void) target;
    (void) target_limit;
    (void) source;
    (void) source_limit;
    (void) offsets;
    (void) flush;
    fail(status);
}

ICU_STUB_EXPORT int32_t ucnv_toUCountPending(const UConverter* converter, UErrorCode* status) {
    (void) converter;
    fail(status);
    return 0;
}

ICU_STUB_EXPORT int32_t ucnv_fromUCountPending(const UConverter* converter, UErrorCode* status) {
    (void) converter;
    fail(status);
    return 0;
}

ICU_STUB_EXPORT const char* ucnv_getStandardName(const char* name, const char* standard, UErrorCode* status) {
    (void) name;
    (void) standard;
    fail(status);
    return NULL;
}

ICU_STUB_EXPORT const char* ucnv_getAvailableName(int32_t index) {
    (void) index;
    return NULL;
}

ICU_STUB_EXPORT int32_t ucnv_countAvailable(void) { return 0; }
