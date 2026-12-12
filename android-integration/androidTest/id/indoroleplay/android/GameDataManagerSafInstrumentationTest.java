package id.indoroleplay.android;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Intent;
import android.content.IntentFilter;
import android.test.ActivityInstrumentationTestCase2;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;

/** Device-side smoke test for app wiring and cancellation of the SAF picker. */
@SuppressWarnings("deprecation")
public final class GameDataManagerSafInstrumentationTest extends ActivityInstrumentationTestCase2<GameActivity> {
    public GameDataManagerSafInstrumentationTest() { super(GameActivity.class); }

    public void testImportButtonLaunchesTreePickerAndCancellationReturnsToOnboarding() throws Exception {
        Instrumentation instrumentation = getInstrumentation();
        Instrumentation.ActivityMonitor picker = new Instrumentation.ActivityMonitor(
                new IntentFilter(Intent.ACTION_OPEN_DOCUMENT_TREE),
                new Instrumentation.ActivityResult(Activity.RESULT_CANCELED, null), true);
        instrumentation.addMonitor(picker);
        GameActivity activity = getActivity();
        Button importButton = findButton(activity.getWindow().getDecorView(), "IMPORT GTA SA 2.10 FILES");
        assertNotNull("SAF import button is present", importButton);
        instrumentation.runOnMainSync(importButton::performClick);
        instrumentation.waitForIdleSync();
        assertTrue("tree picker intent was launched", picker.getHits() > 0);
        assertFalse("cancelled picker does not leave import running",
                ((IndoRoleplayApplication) activity.getApplication()).gameData().state() == GameDataManager.State.IMPORTING);
        assertFalse("native runtime remains disabled", ((IndoRoleplayApplication) activity.getApplication()).runtimeAvailable());
        GameDataManager first = ((IndoRoleplayApplication) activity.getApplication()).gameData();
        GameDataManager reopened = new GameDataManager(activity.getApplicationContext());
        assertEquals("manager initialization reads the same durable readiness", first.isReady(), reopened.isReady());
        instrumentation.removeMonitor(picker);
        instrumentation.removeMonitor(picker);
    }

    private static Button findButton(View root, String text) {
        if (root instanceof Button button && text.contentEquals(button.getText())) return button;
        if (root instanceof ViewGroup group) {
            for (int index = 0; index < group.getChildCount(); index++) {
                Button found = findButton(group.getChildAt(index), text);
                if (found != null) return found;
            }
        }
        return null;
    }
}
