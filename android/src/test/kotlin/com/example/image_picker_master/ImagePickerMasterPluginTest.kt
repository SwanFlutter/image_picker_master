package com.example.image_picker_master

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

/*
 * This demonstrates a simple unit test of the Kotlin portion of this plugin's implementation.
 *
 * Once you have built the plugin's example app, you can also run these tests from the command
 * line by running `./gradlew testDebugUnitTest` in the `example/android/` directory, or
 * you can run them directly from IDEs that support JUnit such as Android Studio.
 */

internal class ImagePickerMasterPluginTest {
    @Test
    fun platformVersion_returnsAndroidRelease() {
        assertEquals(
            "Android " + android.os.Build.VERSION.RELEASE,
            ImagePickerMasterPlugin.platformVersion()
        )
    }

    @Test
    fun documentMimeTypes_areNonEmpty() {
        val mimes = ImagePickerMasterPlugin().documentMimeTypesFor(null).toList()

        assertTrue(mimes.contains("application/pdf"))
        assertTrue(mimes.contains("text/plain"))
    }

    @Test
    fun documentMimeTypes_narrowToAllowedExtensions() {
        // Extension → MIME resolution is injected so the test never touches
        // android.webkit.MimeTypeMap (unavailable in a plain JVM unit test).
        val resolve: (String) -> String? = { ext ->
            when (ext) {
                "pdf" -> "application/pdf"
                "docx" -> "application/vnd.openxmlformats-officedocument.wordprocessingml.document"
                else -> null
            }
        }

        val mimes = ImagePickerMasterPlugin()
            .documentMimeTypesFor(listOf("pdf", "docx"), resolve).toList()

        assertTrue(mimes.contains("application/pdf"))
        assertTrue(
            mimes.contains("application/vnd.openxmlformats-officedocument.wordprocessingml.document")
        )
        assertTrue(!mimes.contains("text/plain"))
    }

    @Test
    fun documentMimeTypes_fallBackWhenExtensionUnknown() {
        val mimes = ImagePickerMasterPlugin()
            .documentMimeTypesFor(listOf("definitelynotaknownext")) { null }.toList()

        assertTrue(mimes.contains("application/pdf"))
    }
}