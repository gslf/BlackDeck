/* BlackDeck - mesh core: the message log file.
 *
 * /int/mesh/<mt|mc>.log holds the text messages of one network as raw
 * mesh_msg_t records, in the order they were received or sent. A new message
 * costs one small append. At start the file is replayed into the message store
 * (mesh_msgs.c), which keeps what fits exactly as it did while running.
 *
 * The file is only ever rewritten as a whole, with the messages that are in
 * memory, in two cases:
 *   - the user deleted something (a message or a conversation);
 *   - it carries too many records that the store has already dropped: more
 *     than LOG_SLACK_LOAD when it is loaded, which is where this normally
 *     happens, or LOG_SLACK_RUN while running, for a device that is never
 *     switched off.
 * So flash wear stays at one record per message plus one rewrite every couple
 * of thousand messages. A rewrite goes to a second file that then takes the
 * place of the log; if power fails in between, the next start finds that file
 * and uses it. */
#include "mesh/mesh_i.h"

/* Records in the file beyond those in memory that trigger a rewrite: at load, and while running. */
#define LOG_SLACK_LOAD ((uint32_t)MESH_MSGS_MAX)
#define LOG_SLACK_RUN  (4u * MESH_MSGS_MAX)

static uint32_t log_records;                 /* records in the log file of the running network */

/* Replace the log file with exactly the messages in memory. Does nothing
 * while no network is running. If the new file cannot be written completely
 * the old one is kept. */
void mesh_log_rewrite(void)
{
    char path[MESH_PATH_MAX], fresh[MESH_PATH_MAX];
    int n = mesh_msg_count();
    bool ok = true;

    if (!mesh_proto())
        return;
    mesh_file_path("log", path, sizeof path);
    mesh_file_path("new", fresh, sizeof fresh);
    if (!n) {                                /* nothing left: no file at all */
        fs_remove(path);
        log_records = 0;
        return;
    }
    fs_mkdir(MESH_DIR);
    FILE *f = fs_open(fresh, "wb");
    if (!f)
        return;
    for (int i = 0; i < n && ok; i++)
        ok = fwrite(mesh_msg_at(i), sizeof(mesh_msg_t), 1, f) == 1;
    if (fclose(f) != 0)
        ok = false;
    if (!ok) {
        fs_remove(fresh);
        return;
    }
    fs_remove(path);                         /* a rename does not replace an existing file on FAT */
    if (fs_rename(fresh, path))
        log_records = (uint32_t)n;
}

/* Append message m to the log file of the running network, and rewrite the
 * file when it has collected too many records that are no longer in memory. */
void mesh_log_append(const mesh_msg_t *m)
{
    char path[MESH_PATH_MAX];

    if (!mesh_proto())
        return;
    fs_mkdir(MESH_DIR);
    FILE *f = fs_open(mesh_file_path("log", path, sizeof path), "ab");
    if (f) {
        if (fwrite(m, sizeof *m, 1, f) == 1)
            log_records++;
        fclose(f);
    }
    if (log_records > (uint32_t)mesh_msg_count() + LOG_SLACK_RUN)
        mesh_log_rewrite();
}

/* Empty the store and replay the current network's log file into it, oldest
 * record first; a trailing partial record is ignored. Then rewrite the file if
 * it holds too many records that did not stay in memory. Called by
 * mesh_restart() once the network is running. */
void mesh_log_load(void)
{
    char path[MESH_PATH_MAX], fresh[MESH_PATH_MAX];
    mesh_msg_t m;

    mesh_msgs_clear();
    log_records = 0;
    mesh_file_path("log", path, sizeof path);
    mesh_file_path("new", fresh, sizeof fresh);
    if (!fs_stat(path, NULL, NULL))
        fs_rename(fresh, path);              /* a rewrite was interrupted after the old log was removed */
    else
        fs_remove(fresh);                    /* or before: the old log is the complete one */

    FILE *f = fs_open(path, "rb");
    if (!f)
        return;
    while (fread(&m, sizeof m, 1, f) == 1) {
        mesh_msgs_add(&m);
        log_records++;
    }
    fclose(f);

    if (log_records > (uint32_t)mesh_msg_count() + LOG_SLACK_LOAD)
        mesh_log_rewrite();
}
