// Capture-task lifecycle host tests: the real main/tuner_audio.c runs on the
// fake runtime in tests/demo_stubs (same shape as
// tests/test_demo_audio_runtime.c; queue support and bsp_audio_init live
// here because the demo runtime has neither). Pins the deep-sleep hand-off
// contract: the audio data path (bsp_audio_read/write, the sleep and format
// calls) belongs to the capture task and, after a completed stop, to the
// caller - the sleeper - only; the capture task acknowledges
// tuner_audio_stop() before the sleeper may tear I2S down. The one
// exception is the output volume: tuner_audio_set_volume() runs on the
// input task (and once at boot), which shares no mutable state with the
// read path. Also pins: a reference tone in flight is never truncated by a
// stop (pinned mid-tone at the second write, with the semaphore verified
// low for the whole playback); a timed-out stop keeps the task handle
// valid for a retry and every stop - first call, retry after a timeout,
// auto-ack, and the stop at the end of each scenario - waits exactly the
// configured timeout; two stops in a row succeed; a fresh init clears the
// stop flag and the stale jobs.
#ifdef NDEBUG
#error "this test is meaningless without assert()"
#endif
#include "demo_stubs/demo_runtime.c"

// bsp_audio_init is wired by the board on device and absent from the demo
// runtime; count calls instead of driving real hardware. Declared before
// tuner_audio.c so its call sites compile.
static unsigned test_audio_inits;
esp_err_t bsp_audio_init(void) {
    test_audio_inits++;
    return ESP_OK;
}

#include "../main/tuner_audio.c"

// FIFO queues: demo_runtime.c covers tasks and semaphores only. The cap
// must cover every tuner_audio_init in this file (each one creates a job
// queue; deleted slots still consume a pool entry).
#define TEST_QUEUE_MAX_ITEMS 8
#define TEST_QUEUE_MAX_BYTES 32
#define TEST_QUEUE_MAX_COUNT 16
struct test_queue {
    unsigned char store[TEST_QUEUE_MAX_ITEMS][TEST_QUEUE_MAX_BYTES];
    unsigned item_size, depth, head, count;
    bool deleted;
};
static struct test_queue test_queues[TEST_QUEUE_MAX_COUNT];
static unsigned test_queue_count;

QueueHandle_t xQueueCreate(unsigned length, unsigned item_size) {
    assert(test_queue_count < TEST_QUEUE_MAX_COUNT);
    assert(length <= TEST_QUEUE_MAX_ITEMS && item_size <= TEST_QUEUE_MAX_BYTES);
    struct test_queue *queue = &test_queues[test_queue_count++];
    *queue = (struct test_queue){ .item_size = item_size, .depth = length };
    return queue;
}

BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t ticks) {
    (void)ticks;
    assert(queue && !queue->deleted && item);
    if (queue->count >= queue->depth) return pdFALSE;
    memcpy(queue->store[(queue->head + queue->count) % TEST_QUEUE_MAX_ITEMS],
           item, queue->item_size);
    queue->count++;
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t ticks) {
    (void)ticks;
    assert(queue && !queue->deleted && item);
    if (!queue->count) return pdFALSE;
    memcpy(item, queue->store[queue->head], queue->item_size);
    queue->head = (queue->head + 1) % TEST_QUEUE_MAX_ITEMS;
    queue->count--;
    return pdTRUE;
}

void vQueueDelete(QueueHandle_t queue) {
    assert(queue && !queue->deleted);
    queue->deleted = true;
}

// The stop request the task can only see between rounds: the fake runtime
// has no preemption, so a test hooks bsp_audio_read / bsp_audio_write to set
// s_stop mid-run (the round in flight still completes - stop never truncates
// work). Every hook also records whether the stop semaphore was already
// given at that moment: the give belongs after the capture loop, so an
// early give (which would let stop() tear I2S down under live work) fails
// the test.
static bool test_gave_early;

static void note_gave_early(void) {
    test_gave_early = test_gave_early || s_stopped->available;
}

static void request_stop_in_read_hook(void) {
    s_stop = true;
    note_gave_early();
}

static void request_stop_on_third_read(void) {
    if (test_read_calls >= 3) s_stop = true;
    note_gave_early();
}

static void request_stop_on_second_write(void) {
    if (test_write_calls == 2) {
        s_stop = true;
        note_gave_early();
    }
}

/* Every tuner_audio_stop() must request exactly the configured wait (the
 * fake runtime does not simulate time; only this record observes it).
 * Covers the first stop, the retry after a timeout, the auto-ack stops
 * and the stop at the end of each scenario. A stop with no task left
 * performs no take at all - the record then still holds the previous
 * wait, which this asserts unchanged. */
static void expect_stop(esp_err_t want) {
    assert(tuner_audio_stop() == want);
    assert(test_last_take_ticks ==
           (TickType_t)pdMS_TO_TICKS(TUNER_AUDIO_STOP_MS));
}

int main(void) {
    QueueHandle_t events = xQueueCreate(8, sizeof(tuner_event_t));

    // Init cleans up after itself when either allocation fails.
    test_sem_fails = true;
    assert(tuner_audio_init(events) == ESP_ERR_NO_MEM);
    assert(!s_task && !s_stopped && !s_job_q);
    test_sem_fails = false;
    test_create_fails = true;
    assert(tuner_audio_init(events) == ESP_ERR_NO_MEM);
    assert(!s_task && !s_stopped && !s_job_q);
    test_create_fails = false;
    assert(tuner_audio_init(events) == ESP_OK);
    TaskHandle_t first = s_task;

    // Capture until the hook asks for a stop mid-round: the third round in
    // flight completes (three reads, three events), then the task
    // acknowledges.
    test_read_calls = 0;
    test_read_hook = request_stop_on_third_read;
    test_run_worker(first);
    assert(test_read_calls == 3);
    assert(s_stopped && s_stopped->available);
    tuner_event_t ev;
    assert(xQueueReceive(events, &ev, 0) == pdTRUE && ev.kind == TUNER_EV_PITCH);
    assert(xQueueReceive(events, &ev, 0) == pdTRUE && ev.kind == TUNER_EV_PITCH);
    assert(xQueueReceive(events, &ev, 0) == pdTRUE && ev.kind == TUNER_EV_PITCH);
    assert(xQueueReceive(events, &ev, 0) == pdFALSE);
    expect_stop(ESP_OK);
    assert(!s_task && first->deleted && !s_stopped);
    assert(test_read_calls == 3);   // a stopped task never reads again
    assert(!test_gave_early);       // the give came only after the loop exited

    // A stop whose task does not confirm times out: the handle stays valid,
    // the retry joins the very same task, and the exit run captured nothing.
    assert(tuner_audio_init(events) == ESP_OK);
    TaskHandle_t second = s_task;
    test_read_hook = NULL;
    test_read_calls = 0;
    expect_stop(ESP_ERR_TIMEOUT);
    assert(s_task == second && !second->deleted && s_stop);
    test_run_worker(second);   // the acknowledgement arrives after the timeout
    assert(s_task == second && !second->deleted && s_stopped->available);
    assert(test_read_calls == 0);
    expect_stop(ESP_OK);       // the retry waits the full timeout again
    assert(!s_task && second->deleted);

    // Two stops in a row succeed; with auto-ack the take itself runs the
    // worker to its acknowledgement. The second stop finds no task left
    // (no take happens; expect_stop pins the record still at the timeout).
    test_auto_ack = true;
    assert(tuner_audio_init(events) == ESP_OK);
    expect_stop(ESP_OK);
    expect_stop(ESP_OK);
    assert(!s_task);
    test_auto_ack = false;

    // A reference tone in flight is never truncated by a stop: 100 ms at
    // 16 kHz is 1600 samples -> 4 chunk writes, then capture stops.
    assert(tuner_audio_init(events) == ESP_OK);
    TaskHandle_t player = s_task;
    test_read_calls = test_write_calls = 0;
    test_gave_early = false;
    tuner_audio_tone(60, 100);
    test_read_hook = request_stop_in_read_hook;
    test_run_worker(player);
    assert(test_write_calls == 4);
    assert(test_read_calls == 1);
    assert(!test_gave_early);
    test_read_hook = NULL;
    expect_stop(ESP_OK);

    // A 1200 ms reference tone with the stop requested at the second write:
    // every chunk write still completes (38 writes for 19200 samples), no
    // capture round starts afterwards, the semaphore was low for the whole
    // playback (an early give would tear I2S down under the tone), and the
    // handshake succeeds once the loop has exited.
    assert(tuner_audio_init(events) == ESP_OK);
    TaskHandle_t player2 = s_task;
    test_read_calls = test_write_calls = 0;
    test_gave_early = false;
    test_write_hook = request_stop_on_second_write;
    tuner_audio_tone(60, 1200);
    test_run_worker(player2);
    assert(test_write_calls == 38);
    assert(test_read_calls == 0);
    assert(!test_gave_early);
    test_write_hook = NULL;
    expect_stop(ESP_OK);

    // Same for the lock chime: a stop requested between its two notes (the
    // second write) must not truncate the chime - both notes play completely.
    assert(tuner_audio_init(events) == ESP_OK);
    TaskHandle_t chime = s_task;
    test_write_calls = 0;
    test_gave_early = false;
    test_write_hook = request_stop_on_second_write;
    tuner_audio_cue();
    test_run_worker(chime);
    assert(test_write_calls == 8);           // 2 x 120 ms notes, 4 chunks each
    assert(!test_gave_early);
    test_write_hook = NULL;
    expect_stop(ESP_OK);

    // Two queued jobs drain completely before capture resumes: no frame is
    // read between them (the runaway read guard keeps a broken drain
    // bounded, and the first capture read asks for the stop).
    assert(tuner_audio_init(events) == ESP_OK);
    TaskHandle_t queued = s_task;
    test_read_calls = test_write_calls = 0;
    test_gave_early = false;
    tuner_audio_tone(60, 100);
    tuner_audio_tone(62, 100);
    test_read_hook = request_stop_in_read_hook;
    test_run_worker(queued);
    assert(test_write_calls == 8);           // both tones played completely
    assert(test_read_calls == 1);            // capture resumed only after both
    assert(!test_gave_early);
    test_read_hook = NULL;
    expect_stop(ESP_OK);

    // After a completed stop, cue/tone just queue into the stale job queue
    // (no crash), and a fresh init clears the stop flag and the stale jobs:
    // the new task captures again instead of exiting at once, and it does
    // not replay the previous round's cue/tone.
    tuner_audio_cue();
    tuner_audio_tone(69, 50);
    assert(tuner_audio_init(events) == ESP_OK);
    TaskHandle_t again = s_task;
    test_read_calls = 0;
    test_write_calls = 0;
    test_gave_early = false;
    test_read_hook = request_stop_in_read_hook;
    test_run_worker(again);
    assert(test_read_calls >= 1);
    assert(test_write_calls == 0);
    assert(!test_gave_early);
    expect_stop(ESP_OK);

    puts("tuner audio worker lifecycle tests: PASS");
    return 0;
}
