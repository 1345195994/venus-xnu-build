/*
 * libvenus-uifix.dylib: runtime UIKit / CoreImage fixes for Xiaomi Mi 11 venus
 * (1440x3200 @3x = 480pt portrait, no AGX EAGL GPU in app processes).
 *
 * Fix 1 (UIKitCore keyboard geometry):
 *   +[UIKeyboardLayoutStar keyboardSizeForInputMode:screenTraits:keyboardType:]
 *   returns Apple's hardcoded 414pt PortraitTruffle width even though venus is
 *   480pt wide. That shifts QWERTY/Pinyin/Emoji right by +33pt (+99px) and
 *   causes tapping 123 (More-Key) to emit sizeDidChange=YES (480 != 414) ->
 *   -[UIKeyboardImpl setFrame:] -> updateLayout -> setToInitialKeyplane,
 *   immediately resetting Numbers-And-Punctuation back to alphabetic.
 *   We return screenTraits.keyboardWidth (480pt) for portrait iPhone while
 *   preserving landscape safe-area width (662pt).
 *
 * Fix 2 (CoreImage null-EAGL crash guard):
 *   On venus only backboardd has libsweet-gl.dylib; other .app processes have
 *   no EAGL/Metal driver so +[CIContext internalGLContextWithOptions:] builds
 *   a CI::GLContext with a zeroed GL dispatch table and immediately SIGSEGVs
 *   jumping to NULL at glDisable(GL_DEPTH_TEST) (e.g. SpringBoard's
 *   [CUIShapeEffectStack sharedCIContext]). Returning NULL from
 *   internalGLContextWithOptions: when no EAGL driver is loaded prevents the
 *   SIGSEGV cleanly.
 *
 * Fix 3 (UIKit dictation availability loop):
 *   Kernel thread samples on venus caught Spotlight/Preferences continuously
 *   cycling through UIKeyboardInputModeController ->
 *   updateEnabledDictationLanguages -> dictationIsFunctional ->
 *   AFDictationConnection availability callbacks.  Dictation is unusable on
 *   this port (the speech services have no matching hardware and crash in a
 *   loop), while every check copies dictionaries and republishes availability
 *   notifications.  Make +[UIDictationController dictationIsFunctional]
 *   return false so the keyboard input-mode controller completes its update
 *   instead of entering the retry loop.  This affects only dictation; normal
 *   keyboard layouts, Pinyin, English and emoji remain available.
 *
 * Links ONLY /usr/lib/libSystem.B.dylib (zero UIKit/CoreImage/ObjC link deps).
 */
#include <CoreGraphics/CGGeometry.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void *(*objc_getClass_t)(const char *);
typedef void *(*sel_registerName_t)(const char *);
typedef void *(*class_getClassMethod_t)(void *, void *);
typedef void *(*method_getImplementation_t)(void *);
typedef void *(*method_setImplementation_t)(void *, void *);
typedef double (*msgSend_double_t)(void *, void *);
typedef long (*msgSend_long_t)(void *, void *);
typedef bool (*msgSend_bool_t)(void *, void *);
typedef CGSize (*kbSize_imp_t)(void *, void *, void *, void *, long);

static kbSize_imp_t g_orig_kbSize = NULL;
static void *g_sel_keyboardWidth = NULL;
static void *g_sel_idiom = NULL;
static void *g_sel_isFloating = NULL;
static void *g_sel_isMinor = NULL;
static void *g_msgSend = NULL;
static volatile int g_uikit_hooked = 0;
static volatile int g_ci_hooked = 0;
static volatile int g_dictation_hooked = 0;

static CGSize
venus_keyboardSizeForInputMode(void *self, void *cmd, void *mode, void *traits, long kbType)
{
	CGSize sz = g_orig_kbSize(self, cmd, mode, traits, kbType);
	if (traits && g_msgSend && sz.width > 0.0) {
		long idiom = ((msgSend_long_t)g_msgSend)(traits, g_sel_idiom);
		bool floating = ((msgSend_bool_t)g_msgSend)(traits, g_sel_isFloating);
		bool minor = ((msgSend_bool_t)g_msgSend)(traits, g_sel_isMinor);
		if (idiom == 0 && !floating && minor) {
			double kw = ((msgSend_double_t)g_msgSend)(traits, g_sel_keyboardWidth);
			if (kw > sz.width && kw <= 600.0) {
				sz.width = kw;
			}
		}
	}
	return sz;
}

static void *
venus_internalGLContextWithOptions(void *self, void *cmd, void *opts)
{
	(void)self;
	(void)cmd;
	(void)opts;
	return NULL;
}

static bool
venus_dictationIsFunctional(void *self, void *cmd)
{
	(void)self;
	(void)cmd;
	return false;
}

static void
try_hooks(void)
{
	if (g_uikit_hooked && g_ci_hooked && g_dictation_hooked) return;
	void *objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_NOLOAD);
	if (!objc) return;

	objc_getClass_t fn_getClass = (objc_getClass_t)dlsym(objc, "objc_getClass");
	sel_registerName_t fn_sel = (sel_registerName_t)dlsym(objc, "sel_registerName");
	class_getClassMethod_t fn_getCM = (class_getClassMethod_t)dlsym(objc, "class_getClassMethod");
	method_getImplementation_t fn_getIMP = (method_getImplementation_t)dlsym(objc, "method_getImplementation");
	method_setImplementation_t fn_setIMP = (method_setImplementation_t)dlsym(objc, "method_setImplementation");
	void *fn_msgSend = dlsym(objc, "objc_msgSend");
	if (!fn_getClass || !fn_sel || !fn_getCM || !fn_getIMP || !fn_setIMP || !fn_msgSend) {
		return;
	}

	if (!g_uikit_hooked &&
	    dlopen("/System/Library/PrivateFrameworks/UIKitCore.framework/UIKitCore", RTLD_NOLOAD)) {
		void *cls = fn_getClass("UIKeyboardLayoutStar");
		if (cls) {
			void *sel = fn_sel("keyboardSizeForInputMode:screenTraits:keyboardType:");
			void *m = fn_getCM(cls, sel);
			if (m) {
				g_sel_keyboardWidth = fn_sel("keyboardWidth");
				g_sel_idiom = fn_sel("idiom");
				g_sel_isFloating = fn_sel("isFloating");
				g_sel_isMinor = fn_sel("isKeyboardMinorEdgeWidth");
				g_msgSend = fn_msgSend;
				g_orig_kbSize = (kbSize_imp_t)fn_getIMP(m);
				fn_setIMP(m, (void *)venus_keyboardSizeForInputMode);
				g_uikit_hooked = 1;
			}
		}
	}

	if (!g_dictation_hooked &&
	    dlopen("/System/Library/PrivateFrameworks/UIKitCore.framework/UIKitCore", RTLD_NOLOAD)) {
		void *cls = fn_getClass("UIDictationController");
		if (cls) {
			void *sel = fn_sel("dictationIsFunctional");
			void *m = fn_getCM(cls, sel);
			if (m) {
				fn_setIMP(m, (void *)venus_dictationIsFunctional);
				g_dictation_hooked = 1;
			}
		}
	}

	if (!g_ci_hooked &&
	    dlopen("/System/Library/Frameworks/CoreImage.framework/CoreImage", RTLD_NOLOAD)) {
		void *cls = fn_getClass("CIContext");
		if (cls) {
			void *sel = fn_sel("internalGLContextWithOptions:");
			void *m = fn_getCM(cls, sel);
			if (m) {
				fn_setIMP(m, (void *)venus_internalGLContextWithOptions);
				g_ci_hooked = 1;
			}
		}
	}
}

static void
on_image_added(const struct mach_header *mh, intptr_t slide)
{
	(void)mh;
	(void)slide;
	if (!g_uikit_hooked || !g_ci_hooked || !g_dictation_hooked) {
		try_hooks();
	}
}

__attribute__((constructor))
static void
venus_uifix_init(void)
{
	try_hooks();
	if (!g_uikit_hooked || !g_ci_hooked || !g_dictation_hooked) {
		_dyld_register_func_for_add_image(on_image_added);
	}
}
