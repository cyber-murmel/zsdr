# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/multiapp/src/jobtable.h: the bookkeeping of the start/stop jobs of the multiapp host (src/apps.c). The header
is pure C, so a small driver that reads a script from stdin is compiled with gcc and its answers are checked here.

Script words: init COUNT DEPTH; ann run|stop APP LOADED; wd run|stop APP LOADED; begin run|stop APP LOADED IN_USE FORCE (after the word restart: a shell run, which restarts a running app);
fin APP RESULT; boot APP RESULT; state APP LOADED; err APP; close. A number of -1 is JOBS_NONE.
"""

import errno
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

SRC = REPO / "apps/multiapp/src"

PROGRAM = textwrap.dedent("""\
    #include <stdio.h>
    #include <string.h>
    #include "jobtable.h"

    static const char *const plans[] = {"RUN", "DONE_RUNNING", "STOP", "DONE_NOT_LOADED", "REFUSE_IN_USE", "REFUSE_CLOSED"};
    static const char *const states[] = {"stopped", "starting", "running", "stopping"};

    int main(void)
    {
        struct jobs_table table;
        char word[16], kind[16];
        int app, loaded, in_use, force, result;
        int restart = 0;

        jobs_init(&table, 4, 2);
        while (scanf("%15s", word) == 1) {
            if (!strcmp(word, "init")) {
                scanf("%d %d", &app, &loaded);
                jobs_init(&table, (size_t)app, (size_t)loaded);
            } else if (!strcmp(word, "ann") || !strcmp(word, "wd")) {
                scanf("%15s %d %d", kind, &app, &loaded);
                enum jobs_op op = kind[0] == 'r' ? JOBS_OP_RUN : JOBS_OP_STOP;
                if (word[0] == 'a') {
                    printf("ann %d\\n", jobs_announce(&table, op, app, loaded));
                } else {
                    jobs_withdraw(&table, op, app, loaded);
                }
            } else if (!strcmp(word, "begin")) {
                scanf("%15s %d %d %d %d", kind, &app, &loaded, &in_use, &force);
                printf("plan %s\\n", plans[jobs_begin(&table, kind[0] == 'r' ? JOBS_OP_RUN : JOBS_OP_STOP, app,
                                                     loaded, in_use, force, restart)]);
                restart = 0;
            } else if (!strcmp(word, "restart")) {
                restart = 1;
            } else if (!strcmp(word, "fin")) {
                scanf("%d %d", &app, &result);
                jobs_finish(&table, app, result);
            } else if (!strcmp(word, "boot")) {
                scanf("%d %d", &app, &result);
                jobs_note_boot(&table, app, result);
            } else if (!strcmp(word, "state")) {
                scanf("%d %d", &app, &loaded);
                printf("state %s\\n", states[jobs_state(&table, app, loaded)]);
            } else if (!strcmp(word, "err")) {
                scanf("%d", &app);
                printf("err %d\\n", jobs_error(&table, app));
            } else if (!strcmp(word, "close")) {
                jobs_close(&table);
            }
        }
        return 0;
    }
""")


@pytest.fixture(scope="module")
def driver(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc")
    if cc is None:
        pytest.skip("no C compiler")
    work = tmp_path_factory.mktemp("jobs")
    (work / "driver.c").write_text(PROGRAM)
    subprocess.run([cc, "-O1", "-Wall", "-Wno-unused-result", "-I", str(SRC), "-o", str(work / "driver"), str(work / "driver.c")],
                   check=True)

    def run(script):
        out = subprocess.run([str(work / "driver")], input=script, text=True, capture_output=True, check=True)
        return out.stdout.split("\n")[:-1]

    return run


NONE = -1


def test_a_stop_after_a_queued_run_of_another_app_leaves_the_running_one_alone(driver):
    # app 0 runs; a run of app 1 is queued; a stop of app 1 (the page's Stop of the app it showed as starting)
    # is queued behind it. When the stop begins, app 1 is the one that runs, and it stops.
    out = driver("""
        ann run 1 0
        state 1 0
        ann stop 1 0
        begin run 1 0 0 0
        fin 1 0
        state 1 1
        begin stop 1 1 0 0
        state 1 1
        fin 1 0
        state 1 NONE
    """.replace("NONE", "-1"))
    assert out == ["ann 0", "state starting", "ann 0", "plan RUN", "state stopping", "plan STOP", "state stopping",
                   "state stopped"]


def test_a_stop_that_names_an_app_that_does_not_run_does_nothing(driver):
    out = driver("""
        ann stop 1 0
        begin stop 1 0 0 0
        state 0 0
    """)
    assert out == ["ann 0", "plan DONE_NOT_LOADED", "state running"]


def test_a_web_run_of_the_loaded_app_is_done_already(driver):
    assert driver("ann run 2 2\nbegin run 2 2 1 0\n") == ["ann 0", "plan DONE_RUNNING"]


def test_a_shell_run_of_the_loaded_app_restarts_it(driver):
    # "multiapp run X" while X runs loads the file again (doc/apps/multiapp/hot-swap-and-files.md): not "done already".
    out = driver("""
        ann run 2 2
        restart
        begin run 2 2 1 1
        state 2 2
        fin 2 0
        state 2 2
    """)
    assert out == ["ann 0", "plan RUN", "state starting", "state running"]


def test_a_restart_of_an_app_in_use_without_force_is_refused(driver):
    assert driver("ann run 2 2\nrestart\nbegin run 2 2 1 0\n") == ["ann 0", "plan REFUSE_IN_USE"]


def test_a_run_that_was_done_already_clears_the_old_error(driver):
    out = driver("""
        boot 2 -5
        err 2
        ann run 2 2
        begin run 2 2 0 0
        err 2
    """)
    assert out == ["err -5", "ann 0", "plan DONE_RUNNING", "err 0"]


def test_a_run_refused_for_a_client_records_the_error_and_the_next_run_clears_it(driver):
    out = driver("""
        ann run 1 0
        begin run 1 0 1 0
        state 1 0
        err 1
        ann run 1 0
        err 1
    """)
    assert out == ["ann 0", "plan REFUSE_IN_USE", "state stopped", "err %d" % -errno.EADDRINUSE, "ann 0", "err 0"]


def test_a_stop_refused_for_a_client_records_the_error_and_the_app_is_running_not_stopping(driver):
    out = driver("""
        ann stop 0 0
        state 0 0
        begin stop 0 0 1 0
        state 0 0
        err 0
        ann stop 0 0
        begin stop 0 0 0 0
        fin 0 0
        err 0
        state 0 -1
    """)
    assert out == ["ann 0", "state stopping", "plan REFUSE_IN_USE", "state running", "err %d" % -errno.EADDRINUSE,
                   "ann 0", "plan STOP", "err 0", "state stopped"]


def test_a_job_queued_before_a_reboot_was_scheduled_is_refused_when_its_turn_comes(driver):
    out = driver("""
        ann run 1 0
        ann stop 0 0
        close
        begin run 1 0 0 0
        state 1 0
        begin stop 0 0 0 0
        state 0 0
        ann run 2 0
    """)
    assert out == ["ann 0", "ann 0", "plan REFUSE_CLOSED", "state stopped", "plan REFUSE_CLOSED", "state running",
                   "ann -108"]


def test_two_queued_runs_of_one_app_are_counted_and_both_end_the_state_starting(driver):
    out = driver("""
        ann run 1 0
        ann run 1 0
        state 1 0
        begin run 1 0 0 0
        fin 1 0
        state 1 0
        begin run 1 1 0 0
        state 1 1
    """)
    assert out == ["ann 0", "ann 0", "state starting", "plan RUN", "state starting", "plan DONE_RUNNING",
                   "state running"]


def test_a_full_queue_refuses_with_ebusy_and_a_withdrawn_job_frees_its_place(driver):
    out = driver("""
        ann run 1 0
        ann run 2 0
        ann run 3 0
        wd run 2 0
        ann run 3 0
        state 2 0
        state 3 0
    """)
    assert out == ["ann 0", "ann 0", "ann -16", "ann 0", "state stopped", "state starting"]


def test_the_state_follows_the_job_before_it_runs(driver):
    out = driver("""
        ann run 1 0
        state 1 0
        state 0 0
        begin run 1 0 0 0
        state 1 0
        fin 1 -12
        state 1 0
        err 1
    """)
    assert out == ["ann 0", "state starting", "state running", "plan RUN", "state starting", "state stopped", "err -12"]


def test_the_app_that_is_loaded_still_starts_until_its_start_job_is_done(driver):
    out = driver("""
        ann run 1 0
        begin run 1 0 0 0
        state 1 1
        fin 1 0
        state 1 1
    """)
    assert out == ["ann 0", "plan RUN", "state starting", "state running"]


def test_a_run_clears_the_old_error_and_a_failed_boot_start_is_remembered(driver):
    out = driver("""
        boot 1 -5
        err 1
        ann run 1 0
        err 1
        boot 1 0
        err 1
        boot 2 -19
        err 2
        err 3
    """)
    assert out == ["err -5", "ann 0", "err 0", "err 0", "err -19", "err 0"]


def test_a_run_of_an_app_in_use_is_refused_unless_forced(driver):
    out = driver("""
        ann run 1 0
        begin run 1 0 1 0
        ann run 1 0
        begin run 1 0 1 1
        ann stop 0 0
        begin stop 0 0 1 0
    """)
    assert out == ["ann 0", "plan REFUSE_IN_USE", "ann 0", "plan RUN", "ann 0", "plan REFUSE_IN_USE"]


def test_a_stop_of_whatever_runs_is_a_stop_of_the_loaded_app(driver):
    out = driver("""
        ann stop -1 2
        state 2 2
        begin stop -1 2 0 0
        fin 2 0
        state 2 -1
    """)
    assert out == ["ann 0", "state stopping", "plan STOP", "state stopped"]


def test_a_closed_table_takes_no_job_after_a_reboot_is_scheduled(driver):
    out = driver("""
        close
        ann run 1 0
        ann stop 0 0
    """)
    assert out == ["ann -108", "ann -108"]


def test_an_unknown_app_is_stopped_and_has_no_error(driver):
    out = driver("""
        state 9 0
        err 9
        boot 9 -1
        ann run 9 0
    """)
    assert out == ["state stopped", "err 0", "ann 0"]


def test_a_stop_queued_behind_a_start_that_fails_does_nothing(driver):
    # The page's Exit during the start: the stop waits, the start fails, the stop finds nothing loaded.
    out = driver("""
        ann run 1 NONE
        ann stop 1 NONE
        begin run 1 NONE 0 0
        fin 1 -12
        begin stop 1 NONE 0 0
        state 1 NONE
    """.replace("NONE", "-1"))
    assert out == ["ann 0", "ann 0", "plan RUN", "plan DONE_NOT_LOADED", "state stopped"]
