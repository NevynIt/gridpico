#define EMBEDDED_CLI_IMPL
#include "frontends/cli/cli_frontend.h"

#include <stdio.h>
#include <string.h>
#include <limits.h>

static bool routing_pages_bound(const gridpico_cli_frontend *frontend);
static bool routing_pages_opted(const gridpico_cli_frontend *frontend);
static gridpico_result read_paged_routing_metadata(
    gridpico_cli_frontend *frontend, gridpico_patch_routing_metadata **out);
static gridpico_result read_paged_route_status(
    gridpico_cli_frontend *frontend, const gridpico_patch_routing_metadata *metadata,
    const gridpico_local_route *route, gridpico_local_route_status *status);
static gridpico_result write_routing_route(gridpico_cli_write_fn write, void *context,
                                           const gridpico_local_enabled_route *route);
static gridpico_result write_routing_header(gridpico_cli_write_fn write, void *context,
                                            gridpico_revision revision, size_t next,
                                            bool at_end);

_Static_assert(GRIDPICO_CLI_LINE_BYTES <= UINT16_MAX,
               "embedded-cli uses 16-bit configured capacities");

static const char *connection_name(gridpico_patch_connection_state state)
{
    switch (state) {
    case GRIDPICO_PATCH_CONNECTED:
        return "connected";
    case GRIDPICO_PATCH_DISCONNECTED:
        return "disconnected";
    case GRIDPICO_PATCH_AMBIGUOUS:
        return "ambiguous";
    }
    return NULL;
}

static bool bounded_name_length(const char name[GRIDPICO_PATCH_NAME_BYTES], size_t *length)
{
    for (size_t i = 0; i < GRIDPICO_PATCH_NAME_BYTES; ++i) {
        if (name[i] == '\0') {
            *length = i;
            return true;
        }
    }
    return false;
}

static bool write_bytes(gridpico_cli_write_fn write, void *context,
                        const char *bytes, size_t size)
{
    if (write == NULL || bytes == NULL) {
        return false;
    }
    write(context, bytes, size);
    return true;
}

static bool write_text(gridpico_cli_write_fn write, void *context, const char *text)
{
    return write_bytes(write, context, text, strlen(text));
}

static bool write_record(gridpico_cli_write_fn write, void *context,
                         const char *record, size_t size)
{
    return write_bytes(write, context, record, size) &&
           write_bytes(write, context, "\r\n", 2);
}

typedef struct {
    gridpico_cli_frontend *frontend;
    gridpico_cli_write_fn write;
    void *context;
    const gridpico_local_routing_snapshot *routing_snapshot;
    const gridpico_patch_routing_metadata *routing_metadata;
    char line[GRIDPICO_LOCAL_ROUTING_RECORD_BYTES];
    size_t size;
    bool carriage_return;
    bool overflow;
} human_reply_writer;

#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
static const char *human_port_name(const human_reply_writer *writer,
                                   gridpico_port_id id)
{
    const gridpico_cli_frontend *frontend = writer->frontend;
    if (writer->routing_metadata != NULL) {
        const gridpico_patch_inventory *inventory =
            &writer->routing_metadata->graph.registry.inventory;
        for (size_t i = 0; i < inventory->port_count &&
                           i < GRIDPICO_PATCH_MAX_PORTS; ++i) {
            if (inventory->ports[i].id == id) return inventory->ports[i].name;
        }
    }
    if (writer->routing_snapshot != NULL) {
        const gridpico_patch_inventory *inventory =
            &writer->routing_snapshot->graph.registry.inventory;
        for (size_t i = 0; i < inventory->port_count &&
                           i < GRIDPICO_PATCH_MAX_PORTS; ++i) {
            if (inventory->ports[i].id == id) return inventory->ports[i].name;
        }
    }
    if (frontend->routing_scratch != NULL) {
        const gridpico_patch_inventory *inventory =
            &frontend->routing_scratch->graph.registry.inventory;
        for (size_t i = 0; i < inventory->port_count &&
                           i < GRIDPICO_PATCH_MAX_PORTS; ++i) {
            if (inventory->ports[i].id == id) return inventory->ports[i].name;
        }
    }
    const gridpico_patch_inventory *inventory =
        &frontend->snapshot_scratch.inventory;
    for (size_t i = 0; i < inventory->port_count &&
                       i < GRIDPICO_PATCH_MAX_PORTS; ++i) {
        if (inventory->ports[i].id == id) return inventory->ports[i].name;
    }
    return NULL;
}

static const char *human_device_name(const human_reply_writer *writer,
                                     gridpico_device_id id)
{
    const gridpico_cli_frontend *frontend = writer->frontend;
    if (writer->routing_metadata != NULL) {
        const gridpico_patch_inventory *inventory =
            &writer->routing_metadata->graph.registry.inventory;
        for (size_t i = 0; i < inventory->device_count &&
                           i < GRIDPICO_PATCH_MAX_DEVICES; ++i) {
            if (inventory->devices[i].id == id) return inventory->devices[i].name;
        }
    }
    if (writer->routing_snapshot != NULL) {
        const gridpico_patch_inventory *inventory =
            &writer->routing_snapshot->graph.registry.inventory;
        for (size_t i = 0; i < inventory->device_count &&
                           i < GRIDPICO_PATCH_MAX_DEVICES; ++i) {
            if (inventory->devices[i].id == id) return inventory->devices[i].name;
        }
    }
    if (frontend->routing_scratch != NULL) {
        const gridpico_patch_inventory *inventory =
            &frontend->routing_scratch->graph.registry.inventory;
        for (size_t i = 0; i < inventory->device_count &&
                           i < GRIDPICO_PATCH_MAX_DEVICES; ++i) {
            if (inventory->devices[i].id == id) return inventory->devices[i].name;
        }
    }
    const gridpico_patch_inventory *inventory =
        &frontend->snapshot_scratch.inventory;
    for (size_t i = 0; i < inventory->device_count &&
                       i < GRIDPICO_PATCH_MAX_DEVICES; ++i) {
        if (inventory->devices[i].id == id) return inventory->devices[i].name;
    }
    return NULL;
}
#endif

static bool human_emit(gridpico_cli_write_fn write, void *context,
                       const char *text)
{
    return write_text(write, context, text) && write_bytes(write, context, "\r\n", 2);
}

#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
static bool human_render_record(human_reply_writer *writer,
                                const char *line, size_t length)
{
    char output[GRIDPICO_LOCAL_ROUTING_RECORD_BYTES + 96];
    unsigned first = 0;
    unsigned second = 0;
    unsigned third = 0;
    unsigned fourth = 0;
    unsigned long long wide = 0;
    char word1[24] = {0};
    char word2[24] = {0};
    char word3[32] = {0};
    int used = 0;
    const char *name = NULL;
    const char *device_name = NULL;
    const char *format = NULL;

    if (length == 2 && memcmp(line, "OK", 2) == 0) {
        return human_emit(writer->write, writer->context, "Done.");
    }
    if (length == 11 && memcmp(line, "ERR INVALID", 11) == 0)
        return human_emit(writer->write, writer->context,
                          "Invalid command or arguments.");
    if (length == 12 && memcmp(line, "ERR CAPACITY", 12) == 0)
        return human_emit(writer->write, writer->context,
                          "Capacity limit: the bounded command or reply is too large.");
    if (length == 15 && memcmp(line, "ERR UNAVAILABLE", 15) == 0)
        return human_emit(writer->write, writer->context,
                          "Unavailable on this session or target; check its current state and retry.");

    if (sscanf(line, "DEVICE %u %23s %31s %n", &first, word1, word3, &used) == 3 &&
        used > 0 && (size_t)used <= length) {
        name = line + used;
        const int size = snprintf(output, sizeof output,
                                  "Device #%u %s: %s; color %s.",
                                  first, name, word1, word3);
        if (size < 0 || (size_t)size >= sizeof output) return false;
        return human_emit(writer->write, writer->context, output);
    }
    if (sscanf(line, "PORT %u %u %23s %23s %31s %n", &first, &second,
               word1, word2, word3, &used) == 5 && used > 0 &&
        (size_t)used <= length) {
        name = line + used;
        device_name = human_device_name(writer, (gridpico_device_id)second);
        const int size = snprintf(output, sizeof output,
                                  "Port #%u %s on device #%u%s%s: %s, %s; Patch slot %s.",
                                  first, name, second, device_name == NULL ? "" : " ",
                                  device_name == NULL ? "" : device_name,
                                  word1, word2, word3);
        if (size < 0 || (size_t)size >= sizeof output) return false;
        return human_emit(writer->write, writer->context, output);
    }
    if (sscanf(line, "STATUS %llu %u %u %u %u", &wide, &first, &second,
               &third, &fourth) == 5) {
        const int size = snprintf(output, sizeof output,
                                  "Status at revision %llu: %u devices, %u ports, %u active and %u pending routes.",
                                  wide, first, second, third, fourth);
        if (size < 0 || (size_t)size >= sizeof output) return false;
        return human_emit(writer->write, writer->context, output);
    }
    if (sscanf(line, "COLOR %u %31s", &first, word3) == 2) {
        device_name = human_device_name(writer, (gridpico_device_id)first);
        const int size = snprintf(output, sizeof output,
                                  "Color for device #%u%s%s: %s.", first,
                                  device_name == NULL ? "" : " ",
                                  device_name == NULL ? "" : device_name, word3);
        if (size < 0 || (size_t)size >= sizeof output) return false;
        return human_emit(writer->write, writer->context, output);
    }
    if (sscanf(line, "ROUTING %llu %31s", &wide, word3) == 2) {
        if (strcmp(word3, "-") == 0) {
            const int size = snprintf(output, sizeof output,
                                      "Routing revision %llu: end of snapshot.", wide);
            if (size < 0 || (size_t)size >= sizeof output) return false;
        } else {
            const int size = snprintf(output, sizeof output,
                                      "Routing revision %llu. Continue with `routing %llu %s`.",
                                      wide, wide, word3);
            if (size < 0 || (size_t)size >= sizeof output) return false;
        }
        return human_emit(writer->write, writer->context, output);
    }
    if (sscanf(line, "ROUTE %u %u %23s %23s", &first, &second,
               word1, word2) == 4) {
        const char *source_name = human_port_name(writer, (gridpico_port_id)first);
        const char *destination_name = human_port_name(writer, (gridpico_port_id)second);
        const int size = snprintf(output, sizeof output,
                                  "Route from port #%u%s%s to port #%u%s%s (%s): %s.",
                                  first, source_name == NULL ? "" : " ",
                                  source_name == NULL ? "" : source_name,
                                  second, destination_name == NULL ? "" : " ",
                                  destination_name == NULL ? "" : destination_name,
                                  word1, word2);
        if (size < 0 || (size_t)size >= sizeof output) return false;
        return human_emit(writer->write, writer->context, output);
    }
    if (sscanf(line, "BINDING %u %u %23s %23s %23s %n", &first, &second,
               word1, word2, word3, &used) == 5 && used > 0 &&
        (size_t)used <= length) {
        name = line + used;
        device_name = human_device_name(writer, (gridpico_device_id)second);
        const int size = snprintf(output, sizeof output,
                                  "Binding %s (port #%u on device #%u%s%s): %s, %s, %s.",
                                  name, first, second, device_name == NULL ? "" : " ",
                                  device_name == NULL ? "" : device_name,
                                  word1, word2, word3);
        if (size < 0 || (size_t)size >= sizeof output) return false;
        return human_emit(writer->write, writer->context, output);
    }
    if (length >= sizeof("COMMAND ") - 1 &&
        memcmp(line, "COMMAND ", sizeof("COMMAND ") - 1) == 0) {
        const int size = snprintf(output, sizeof output, "Command: %.*s",
                                  (int)(length - (sizeof("COMMAND ") - 1)),
                                  line + sizeof("COMMAND ") - 1);
        if (size < 0 || (size_t)size >= sizeof output) return false;
        return human_emit(writer->write, writer->context, output);
    }

    if (length >= 4 && memcmp(line, "LOG ", 4) == 0) format = "Log";
    else if (length >= sizeof("AUTO_EXPLAIN ") - 1 &&
             memcmp(line, "AUTO_EXPLAIN ", sizeof("AUTO_EXPLAIN ") - 1) == 0)
        format = "Automatic-routing explanation";
    else if (length >= sizeof("AUTO_SKIP ") - 1 &&
             memcmp(line, "AUTO_SKIP ", sizeof("AUTO_SKIP ") - 1) == 0)
        format = "Skipped automatic route";
    else if (length >= sizeof("AUTO ") - 1 &&
             memcmp(line, "AUTO ", sizeof("AUTO ") - 1) == 0)
        format = "Automatic routing";
    else if (length >= sizeof("APC ") - 1 &&
             memcmp(line, "APC ", sizeof("APC ") - 1) == 0) format = "APC roles";
    else if (length >= sizeof("FORWARDING ") - 1 &&
             memcmp(line, "FORWARDING ", sizeof("FORWARDING ") - 1) == 0)
        format = "Master forwarding";
    else if (length >= sizeof("PANIC_STAGE ") - 1 &&
             memcmp(line, "PANIC_STAGE ", sizeof("PANIC_STAGE ") - 1) == 0)
        format = "All-notes-off stage";
    else if (length >= sizeof("PANIC_OUT ") - 1 &&
             memcmp(line, "PANIC_OUT ", sizeof("PANIC_OUT ") - 1) == 0)
        format = "All-notes-off output";
    else if (length >= sizeof("PANIC_WINDOW ") - 1 &&
             memcmp(line, "PANIC_WINDOW ", sizeof("PANIC_WINDOW ") - 1) == 0)
        format = "Panic timing window";
    else if (length >= sizeof("TRANSFORM ") - 1 &&
             memcmp(line, "TRANSFORM ", sizeof("TRANSFORM ") - 1) == 0)
        format = "Route transform";
    else if (length >= sizeof("TRANSPORT ") - 1 &&
             memcmp(line, "TRANSPORT ", sizeof("TRANSPORT ") - 1) == 0)
        format = "Transport";
    else format = "Result";

    const size_t prefix = strlen(format);
    if (prefix + 2 + length >= sizeof output) return false;
    memcpy(output, format, prefix);
    output[prefix] = ':';
    output[prefix + 1] = ' ';
    memcpy(output + prefix + 2, line, length);
    output[prefix + 2 + length] = '\0';
    return human_emit(writer->write, writer->context, output);
}
#else
static bool human_render_record(human_reply_writer *writer,
                                const char *line, size_t length)
{
    const char *label = "Result";
    const char *body = line;
    size_t body_size = length;
    if (length == 2 && memcmp(line, "OK", 2) == 0)
        return human_emit(writer->write, writer->context, "Done.");
    if (length == sizeof("ERR INVALID") - 1 &&
        memcmp(line, "ERR INVALID", sizeof("ERR INVALID") - 1) == 0)
        return human_emit(writer->write, writer->context,
                          "Invalid command or arguments.");
    if (length == sizeof("ERR CAPACITY") - 1 &&
        memcmp(line, "ERR CAPACITY", sizeof("ERR CAPACITY") - 1) == 0)
        return human_emit(writer->write, writer->context,
                          "Capacity limit: the bounded command or reply is too large.");
    if (length == sizeof("ERR UNAVAILABLE") - 1 &&
        memcmp(line, "ERR UNAVAILABLE", sizeof("ERR UNAVAILABLE") - 1) == 0)
        return human_emit(writer->write, writer->context,
                          "Unavailable on this session or target; check its current state and retry.");
    if (length >= sizeof("COMMAND ") - 1 &&
        memcmp(line, "COMMAND ", sizeof("COMMAND ") - 1) == 0) {
        const char *detail = line + sizeof("COMMAND ") - 1;
        if (strncmp(detail, "panic | panic status", sizeof("panic | panic status") - 1) == 0 ||
            strncmp(detail, "panic status", sizeof("panic status") - 1) == 0) {
            const char *human_panic = writer->frontend->apply_panic != NULL
                ? "panic starts the combined Panic action; panic status reads only the CC123 stage."
                : "panic status reads only the CC123 stage; this binding is read-only.";
            return human_emit(writer->write, writer->context, human_panic);
        }
        if (strncmp(detail, "help [command]", sizeof("help [command]") - 1) == 0)
            return human_emit(writer->write, writer->context,
                              "Tip: append ` -m` to a command for Machine records.");
        label = "Command";
        body = detail;
        body_size = length - (sizeof("COMMAND ") - 1);
    } else if (length >= sizeof("DEVICE ") - 1 &&
               memcmp(line, "DEVICE ", sizeof("DEVICE ") - 1) == 0) {
        label = "Device"; body = line + sizeof("DEVICE ") - 1;
        body_size = length - (sizeof("DEVICE ") - 1);
    } else if (length >= sizeof("PORT ") - 1 &&
               memcmp(line, "PORT ", sizeof("PORT ") - 1) == 0) {
        label = "Port"; body = line + sizeof("PORT ") - 1;
        body_size = length - (sizeof("PORT ") - 1);
    } else if (length >= sizeof("STATUS ") - 1 &&
               memcmp(line, "STATUS ", sizeof("STATUS ") - 1) == 0) {
        label = "Status"; body = line + sizeof("STATUS ") - 1;
        body_size = length - (sizeof("STATUS ") - 1);
    } else if (length >= sizeof("COLOR ") - 1 &&
               memcmp(line, "COLOR ", sizeof("COLOR ") - 1) == 0) {
        label = "Color"; body = line + sizeof("COLOR ") - 1;
        body_size = length - (sizeof("COLOR ") - 1);
    } else if (length >= sizeof("ROUTING ") - 1 &&
               memcmp(line, "ROUTING ", sizeof("ROUTING ") - 1) == 0) {
        label = "Routing"; body = line + sizeof("ROUTING ") - 1;
        body_size = length - (sizeof("ROUTING ") - 1);
    } else if (length >= sizeof("ROUTE ") - 1 &&
               memcmp(line, "ROUTE ", sizeof("ROUTE ") - 1) == 0) {
        label = "Route"; body = line + sizeof("ROUTE ") - 1;
        body_size = length - (sizeof("ROUTE ") - 1);
    } else if (length >= sizeof("BINDING ") - 1 &&
               memcmp(line, "BINDING ", sizeof("BINDING ") - 1) == 0) {
        label = "Binding"; body = line + sizeof("BINDING ") - 1;
        body_size = length - (sizeof("BINDING ") - 1);
    } else if (length >= sizeof("LOG ") - 1 &&
               memcmp(line, "LOG ", sizeof("LOG ") - 1) == 0) {
        label = "Log"; body = line + sizeof("LOG ") - 1;
        body_size = length - (sizeof("LOG ") - 1);
    } else if (length >= sizeof("PANIC_STAGE ") - 1 &&
               memcmp(line, "PANIC_STAGE ", sizeof("PANIC_STAGE ") - 1) == 0) {
        label = "Panic stage"; body = line + sizeof("PANIC_STAGE ") - 1;
        body_size = length - (sizeof("PANIC_STAGE ") - 1);
    } else if (length >= sizeof("PANIC_OUT ") - 1 &&
               memcmp(line, "PANIC_OUT ", sizeof("PANIC_OUT ") - 1) == 0) {
        label = "Panic output"; body = line + sizeof("PANIC_OUT ") - 1;
        body_size = length - (sizeof("PANIC_OUT ") - 1);
    } else if (length >= sizeof("FORWARDING ") - 1 &&
               memcmp(line, "FORWARDING ", sizeof("FORWARDING ") - 1) == 0) {
        label = "Forwarding"; body = line + sizeof("FORWARDING ") - 1;
        body_size = length - (sizeof("FORWARDING ") - 1);
    } else if (length >= sizeof("APC ") - 1 &&
               memcmp(line, "APC ", sizeof("APC ") - 1) == 0) {
        label = "APC roles"; body = line + sizeof("APC ") - 1;
        body_size = length - (sizeof("APC ") - 1);
    } else if (length >= sizeof("TRANSFORM ") - 1 &&
               memcmp(line, "TRANSFORM ", sizeof("TRANSFORM ") - 1) == 0) {
        label = "Transform"; body = line + sizeof("TRANSFORM ") - 1;
        body_size = length - (sizeof("TRANSFORM ") - 1);
    } else if (length >= sizeof("AUTO_EXPLAIN ") - 1 &&
               memcmp(line, "AUTO_EXPLAIN ", sizeof("AUTO_EXPLAIN ") - 1) == 0) {
        label = "Automatic-routing detail"; body = line + sizeof("AUTO_EXPLAIN ") - 1;
        body_size = length - (sizeof("AUTO_EXPLAIN ") - 1);
    } else if (length >= sizeof("AUTO_SKIP ") - 1 &&
               memcmp(line, "AUTO_SKIP ", sizeof("AUTO_SKIP ") - 1) == 0) {
        label = "Skipped automatic route"; body = line + sizeof("AUTO_SKIP ") - 1;
        body_size = length - (sizeof("AUTO_SKIP ") - 1);
    } else if (length >= sizeof("AUTO ") - 1 &&
               memcmp(line, "AUTO ", sizeof("AUTO ") - 1) == 0) {
        label = "Automatic routing"; body = line + sizeof("AUTO ") - 1;
        body_size = length - (sizeof("AUTO ") - 1);
    } else if (length >= sizeof("COMMAND ") - 1 &&
               memcmp(line, "COMMAND ", sizeof("COMMAND ") - 1) == 0) {
        label = "Command"; body = line + sizeof("COMMAND ") - 1;
        body_size = length - (sizeof("COMMAND ") - 1);
    } else if (length >= sizeof("ERR ") - 1 &&
               memcmp(line, "ERR ", sizeof("ERR ") - 1) == 0) {
        label = "Operation error"; body = line + sizeof("ERR ") - 1;
        body_size = length - (sizeof("ERR ") - 1);
    }
    return write_text(writer->write, writer->context, label) &&
           write_text(writer->write, writer->context, ": ") &&
           write_bytes(writer->write, writer->context, body, body_size) &&
           write_bytes(writer->write, writer->context, "\r\n", 2);
}
#endif

static void human_reply_write(void *context, const char *bytes, size_t size)
{
    human_reply_writer *writer = context;
    if (writer->overflow) return;
    for (size_t i = 0; i < size; ++i) {
        const char byte = bytes[i];
        if (writer->carriage_return) {
            writer->carriage_return = false;
            if (byte == '\n') {
                writer->line[writer->size] = '\0';
                if (!human_render_record(writer, writer->line, writer->size)) {
                    writer->overflow = true;
                    return;
                }
                writer->size = 0;
                continue;
            }
        }
        if (byte == '\r') {
            writer->carriage_return = true;
        } else if (writer->size + 1 < sizeof writer->line) {
            writer->line[writer->size++] = byte;
        } else {
            writer->overflow = true;
            return;
        }
    }
}

#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static void human_reply_use_routing_snapshot(
    gridpico_cli_write_fn write, void *context,
    const gridpico_local_routing_snapshot *snapshot)
{
    if (write == human_reply_write && context != NULL)
        ((human_reply_writer *)context)->routing_snapshot = snapshot;
}
#endif

#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
static void human_reply_use_routing_metadata(
    gridpico_cli_write_fn write, void *context,
    const gridpico_patch_routing_metadata *metadata)
{
    if (write == human_reply_write && context != NULL)
        ((human_reply_writer *)context)->routing_metadata = metadata;
}
#endif
#if defined(GRIDPICO_RP2040_MATRIX_CLI)
#define CLI_HELP_ENTRY_CAPACITY 15
#else
#define CLI_HELP_ENTRY_CAPACITY 16
#endif

typedef struct {
    enum {
        CLI_COMMAND_HELP,
        CLI_COMMAND_INVENTORY,
        CLI_COMMAND_STATUS,
        CLI_COMMAND_LOGS,
        CLI_COMMAND_COLOR,
        CLI_COMMAND_ROUTE,
        CLI_COMMAND_ROUTING,
        CLI_COMMAND_APC,
        CLI_COMMAND_TRANSFORM,
        CLI_COMMAND_AUTOROUTE,
        CLI_COMMAND_FORWARDING,
        CLI_COMMAND_PANIC,
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
        CLI_COMMAND_FORMAT,
#endif
        CLI_COMMAND_TRACE,
        CLI_COMMAND_HUBTRACE,
        CLI_COMMAND_BOOTSEL
    } command;
    const char *name;
    const char *detail;
} cli_help_entry;

static const cli_help_entry help_inventory = {
    CLI_COMMAND_INVENTORY, "inventory", "inventory -- list devices and ports"};
static const cli_help_entry help_status = {
    CLI_COMMAND_STATUS, "status", "status -- show the current Patch status"};
static const cli_help_entry help_logs = {
    CLI_COMMAND_LOGS, "logs", "logs -- read retained diagnostic records"};
static const cli_help_entry help_color = {
    CLI_COMMAND_COLOR, "color", "color get <device> | color set <device> #RRGGBB -- read or set a device color"};
static const cli_help_entry help_color_readonly = {
    CLI_COMMAND_COLOR, "color", "color get <device> -- read a device color"};
static const cli_help_entry help_route = {
    CLI_COMMAND_ROUTE, "route", "route <src> <dst> managed|raw [on|off] -- read or set a route, then read back its state"};
static const cli_help_entry help_route_guarded = {
    CLI_COMMAND_ROUTE, "route", "route <src> <dst> managed|raw [on|off]; route <src> <dst> managed on|off if <revision> -- read or set a route with revision guard, then read back committed state"};
static const cli_help_entry help_routing = {
    CLI_COMMAND_ROUTING, "routing", "routing | routing <revision> <offset> -- read a bounded Routing snapshot page"};
static const cli_help_entry help_apc_readonly = {
    CLI_COMMAND_APC, "apc", "apc -- read current APC role ownership"};
static const cli_help_entry help_apc = {
    CLI_COMMAND_APC, "apc", "apc -- read APC roles | apc panel 1 <input|0> if <revision> | apc led 1 <output> mark|unmark if <revision> -- read or explicitly bind APC roles"};
static const cli_help_entry help_transform = {
    CLI_COMMAND_TRANSFORM, "transform", "transform <src> <dst> <semitones> <channel> if <revision> -- guarded live transform on the selected managed branch"};
static const cli_help_entry help_autoroute = {
    CLI_COMMAND_AUTOROUTE, "autoroute", "autoroute -- read the completed automatic-route summary"};
static const cli_help_entry help_autoroute_explain = {
    CLI_COMMAND_AUTOROUTE, "autoroute", "autoroute explain [<revision> <offset>] -- read bounded automatic-route exclusions"};
static const cli_help_entry help_autoroute_both = {
    CLI_COMMAND_AUTOROUTE, "autoroute", "autoroute -- read the completed summary | autoroute explain [<revision> <offset>] -- read bounded automatic-route exclusions"};
static const cli_help_entry help_forwarding = {
    CLI_COMMAND_FORWARDING, "forwarding", "forwarding | forwarding running|paused if <revision> -- read or set the guarded master forwarding gate"};
static const cli_help_entry help_forwarding_readonly = {
    CLI_COMMAND_FORWARDING, "forwarding", "forwarding -- read the master forwarding gate"};
static const cli_help_entry help_panic = {
#if defined(GRIDPICO_RP2040_MATRIX_CLI)
    CLI_COMMAND_PANIC, "panic", "panic | panic status -- start the combined Panic action or read its CC123 stage"};
#else
    CLI_COMMAND_PANIC, "panic", "panic | panic status -- start CC123 All Notes Off or read its stage"};
#endif
static const cli_help_entry help_panic_readonly = {
#if defined(GRIDPICO_RP2040_MATRIX_CLI)
    CLI_COMMAND_PANIC, "panic", "panic status -- read only the current CC123 stage"};
#else
    CLI_COMMAND_PANIC, "panic", "panic status -- read the current CC123 All Notes Off stage"};
#endif
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
static const cli_help_entry help_panic_sweep = {
    CLI_COMMAND_PANIC, "panic", "panic | panic status | panic sweep status | panic sweep if <cycle> -- start/read CC123 or read/guard the timed Note Off sweep"};
#endif
static const cli_help_entry help_trace = {
    CLI_COMMAND_TRACE, "trace", "trace -- request platform TRACE diagnostics"};
static const cli_help_entry help_hubtrace = {
    CLI_COMMAND_HUBTRACE, "hubtrace", "hubtrace -- request platform HUBTRACE diagnostics"};
static const cli_help_entry help_bootsel = {
    CLI_COMMAND_BOOTSEL, "BOOTSEL", "BOOTSEL -- exact uppercase bytes plus LF after DTR; handled by the platform byte parser"};
static const cli_help_entry help_self = {
    CLI_COMMAND_HELP, "help", "help [command] -- list available commands or show command forms"};
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
static const cli_help_entry help_format = {
    CLI_COMMAND_FORMAT, "format", "format machine|human -- select terse records or readable replies for this session"};
#endif
static const cli_help_entry help_color_get = {
    CLI_COMMAND_COLOR, "color get", "color get <device> -- read a device color"};
static const cli_help_entry help_color_set = {
    CLI_COMMAND_COLOR, "color set", "color set <device> #RRGGBB -- set and read back a device color"};

static const cli_help_entry *const command_table[] = {
    &help_self,
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    &help_format,
#endif
    &help_inventory, &help_status, &help_logs, &help_color,
    &help_route, &help_routing, &help_apc_readonly, &help_transform, &help_trace,
    &help_autoroute, &help_forwarding, &help_panic, &help_hubtrace, &help_bootsel
};

static const cli_help_entry *command_for_line(const char *line)
{
    const char *end = strchr(line, ' ');
    const size_t name_size = end == NULL ? strlen(line) : (size_t)(end - line);
    for (size_t i = 0; i < sizeof command_table / sizeof command_table[0]; ++i) {
        const cli_help_entry *entry = command_table[i];
        if (strlen(entry->name) == name_size &&
            memcmp(entry->name, line, name_size) == 0) return entry;
    }
    if ((name_size == 5 && memcmp(line, "TRACE", 5) == 0)) return &help_trace;
    if (name_size == 8 && memcmp(line, "HUBTRACE", 8) == 0) return &help_hubtrace;
    return NULL;
}

static size_t help_entries(const gridpico_cli_frontend *frontend,
                           const cli_help_entry **entries, size_t capacity)
{
    size_t count = 0;
    if (capacity < 3) return 0;
    entries[count++] = &help_self;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    if (count < capacity) entries[count++] = &help_format;
#endif
    entries[count++] = &help_inventory;
    entries[count++] = &help_status;
    if (frontend->read_logs != NULL && count < capacity) entries[count++] = &help_logs;
    if (frontend->read_device_color != NULL && count < capacity) {
        entries[count++] = frontend->set_device_color != NULL
                               ? &help_color : &help_color_readonly;
    }
    const bool target_callbacks = routing_pages_opted(frontend) ||
                                  frontend->routing_read_route != NULL ||
                                  frontend->routing_set_route != NULL ||
                                  frontend->routing_read != NULL;
    const bool route_pair = target_callbacks
        ? frontend->routing_read_route != NULL && frontend->routing_set_route != NULL
        : frontend->read_local_route != NULL && frontend->set_local_route != NULL;
    if (route_pair && count < capacity) {
        const bool guarded = routing_pages_opted(frontend)
            ? frontend->routing_read_metadata != NULL &&
              frontend->routing_read_guarded_pair != NULL &&
              frontend->routing_set_route != NULL
            : frontend->routing_read != NULL &&
              frontend->routing_read_route != NULL &&
              frontend->routing_set_route != NULL &&
              frontend->routing_scratch != NULL;
        entries[count++] = guarded ? &help_route_guarded : &help_route;
    }
    const bool routing_available = routing_pages_opted(frontend)
        ? routing_pages_bound(frontend)
        : (frontend->routing_read != NULL
            ? frontend->routing_scratch != NULL
            : frontend->read_local_routing != NULL);
    if (routing_available && count < capacity)
        entries[count++] = &help_routing;
    if (frontend->read_apc_roles != NULL && count < capacity) {
        entries[count++] = frontend->apply_apc_role != NULL ? &help_apc : &help_apc_readonly;
    }
    if (frontend->apply_note_transform != NULL && count < capacity)
        entries[count++] = &help_transform;
    if (count < capacity) {
        if (frontend->read_auto_route_summary != NULL &&
            frontend->read_auto_route_explain != NULL)
            entries[count++] = &help_autoroute_both;
        else if (frontend->read_auto_route_summary != NULL)
            entries[count++] = &help_autoroute;
        else if (frontend->read_auto_route_explain != NULL)
            entries[count++] = &help_autoroute_explain;
    }
    if (frontend->read_forwarding != NULL && count < capacity) {
        entries[count++] = frontend->apply_forwarding != NULL
                               ? &help_forwarding : &help_forwarding_readonly;
    }
    if (frontend->read_panic != NULL && frontend->panic_scratch != NULL &&
        count < capacity) {
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
        const bool sweep_available = frontend->apply_panic != NULL &&
            frontend->read_panic_sweep != NULL &&
            frontend->apply_panic_sweep != NULL &&
            frontend->panic_sweep_scratch != NULL;
        if (sweep_available)
            entries[count++] = &help_panic_sweep;
        else
#endif
        entries[count++] = frontend->apply_panic != NULL ? &help_panic
                                                          : &help_panic_readonly;
    }
    if (frontend->start_platform != NULL &&
        (frontend->platform_capabilities & GRIDPICO_CLI_PLATFORM_TRACE) != 0 &&
        count < capacity) entries[count++] = &help_trace;
    if (frontend->start_platform != NULL &&
        (frontend->platform_capabilities & GRIDPICO_CLI_PLATFORM_HUBTRACE) != 0 &&
        count < capacity) entries[count++] = &help_hubtrace;
    if ((frontend->platform_capabilities & GRIDPICO_CLI_PLATFORM_BOOTSEL) != 0 &&
        count < capacity) entries[count++] = &help_bootsel;
    return count;
}

static gridpico_result execute_help(gridpico_cli_frontend *frontend, const char *topic,
                                    gridpico_cli_write_fn write, void *context)
{
    const cli_help_entry *entries[CLI_HELP_ENTRY_CAPACITY];
    const size_t count = help_entries(frontend, entries, sizeof entries / sizeof entries[0]);
    if (topic != NULL) {
        if (strcmp(topic, "TRACE") == 0) topic = "trace";
        else if (strcmp(topic, "HUBTRACE") == 0) topic = "hubtrace";
        const cli_help_entry *selected = NULL;
        if (strcmp(topic, "color get") == 0) {
            if (frontend->read_device_color == NULL) return GRIDPICO_UNAVAILABLE;
            selected = &help_color_get;
        } else if (strcmp(topic, "color set") == 0) {
            if (frontend->read_device_color == NULL || frontend->set_device_color == NULL)
                return GRIDPICO_UNAVAILABLE;
            selected = &help_color_set;
        } else {
            for (size_t i = 0; i < count; ++i) {
                if (strcmp(entries[i]->name, topic) == 0) {
                    selected = entries[i];
                    break;
                }
            }
            if (selected == NULL) {
                static const char *const known[] = {
                    "help",
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
                    "format",
#endif
                    "inventory", "status", "logs", "color", "route",
                    "routing", "apc", "transform", "trace", "hubtrace",
                    "autoroute", "forwarding", "panic", "BOOTSEL"
                };
                for (size_t i = 0; i < sizeof known / sizeof known[0]; ++i) {
                    if (strcmp(known[i], topic) == 0) return GRIDPICO_UNAVAILABLE;
                }
                return GRIDPICO_INVALID;
            }
        }
        char record[GRIDPICO_CLI_RECORD_BYTES];
        const int size = snprintf(record, sizeof record, "COMMAND %s", selected->detail);
        if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
        return write_record(write, context, record, (size_t)size)
                   ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
    }
    for (size_t i = 0; i < count; ++i) {
        char record[GRIDPICO_CLI_RECORD_BYTES];
        const int size = snprintf(record, sizeof record, "COMMAND %s", entries[i]->detail);
        if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
        if (!write_record(write, context, record, (size_t)size)) return GRIDPICO_UNAVAILABLE;
    }
    return GRIDPICO_OK;
}

static bool write_quoted_name(gridpico_cli_write_fn write, void *context,
                              const char name[GRIDPICO_PATCH_NAME_BYTES])
{
    size_t length = 0;
    if (!bounded_name_length(name, &length) || !write_text(write, context, "\"")) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = (unsigned char)name[i];
        if (c == '"' || c == '\\') {
            const char escaped[2] = {'\\', (char)c};
            if (!write_bytes(write, context, escaped, sizeof escaped)) {
                return false;
            }
        } else if (c < 0x20 || c == 0x7f) {
            char escaped[7];
            const int count = snprintf(escaped, sizeof escaped, "\\u%04X", c);
            if (count != 6 || !write_bytes(write, context, escaped, 6)) {
                return false;
            }
        } else if (!write_bytes(write, context, (const char *)&name[i], 1)) {
            return false;
        }
    }
    return write_text(write, context, "\"");
}

static int find_device_index(const gridpico_patch_inventory *inventory,
                             gridpico_device_id id)
{
    for (size_t i = 0; i < inventory->device_count; ++i) {
        if (inventory->devices[i].id == id) {
            return (int)i;
        }
    }
    return -1;
}

static bool format_device_record(gridpico_cli_write_fn write, void *context,
                                 const gridpico_patch_device *device,
                                 const gridpico_device_color *color)
{
    char record[GRIDPICO_CLI_RECORD_BYTES];
    const char *state = connection_name(device->state);
    char color_text[8];
    size_t name_length = 0;
    if (state == NULL || !bounded_name_length(device->name, &name_length)) {
        return false;
    }
    if (color->is_set) {
        const int color_size = snprintf(color_text, sizeof color_text, "#%02X%02X%02X",
                                        color->rgb.red, color->rgb.green, color->rgb.blue);
        if (color_size != 7) {
            return false;
        }
    } else {
        memcpy(color_text, "unset", sizeof "unset");
    }
    const int size = snprintf(record, sizeof record, "DEVICE %u %s %s ",
                              (unsigned)device->id, state, color_text);
    if (size < 0 || (size_t)size >= sizeof record ||
        !write_bytes(write, context, record, (size_t)size) ||
        !write_quoted_name(write, context, device->name)) {
        return false;
    }
    return write_record(write, context, "", 0);
}

static bool port_assignment(const gridpico_patch_snapshot *snapshot,
                            const gridpico_patch_port *port, char *output, size_t capacity)
{
    if (!port->patch_eligible) {
        return snprintf(output, capacity, "-") >= 0;
    }
    size_t position = 0;
    for (size_t i = 0; i < snapshot->inventory.port_count; ++i) {
        const gridpico_patch_port *candidate = &snapshot->inventory.ports[i];
        if (!candidate->patch_eligible || candidate->direction != port->direction) {
            continue;
        }
        if (candidate->id == port->id) {
            const char *kind = port->direction == GRIDPICO_PATCH_INPUT ? "row" : "col";
            const int size = snprintf(output, capacity, "%s:1:%zu", kind, position + 1);
            return size >= 0 && (size_t)size < capacity;
        }
        ++position;
    }
    return false;
}

static bool format_port_record(gridpico_cli_write_fn write, void *context,
                               const gridpico_patch_snapshot *snapshot,
                               const gridpico_patch_port *port,
                               const gridpico_apc_patch_snapshot *apc)
{
    char record[GRIDPICO_CLI_RECORD_BYTES];
    char assignment[24];
    const char *state = connection_name(port->state);
    const char *direction = port->direction == GRIDPICO_PATCH_INPUT ? "in" : "out";
    if (state == NULL || port->direction > GRIDPICO_PATCH_OUTPUT) {
        return false;
    }
    if (apc == NULL) {
        if (!port_assignment(snapshot, port, assignment, sizeof assignment)) return false;
    } else {
        const gridpico_port_id *slots = port->direction == GRIDPICO_PATCH_INPUT
                                            ? apc->layout.rows : apc->layout.columns;
        const size_t slot_count = port->direction == GRIDPICO_PATCH_INPUT
                                      ? GRIDPICO_PATCH_SOURCE_ROWS
                                      : GRIDPICO_PATCH_DESTINATION_COLUMNS;
        size_t slot = 0;
        while (slot < slot_count && slots[slot] != port->id) ++slot;
        if (slot == slot_count) {
            memcpy(assignment, "-", 2);
        } else {
            const char *kind = port->direction == GRIDPICO_PATCH_INPUT ? "row" : "col";
            const int count = snprintf(assignment, sizeof assignment, "%s:1:%zu", kind, slot + 1);
            if (count < 0 || (size_t)count >= sizeof assignment) return false;
        }
    }
    const int size = snprintf(record, sizeof record, "PORT %u %u %s %s %s ",
                              (unsigned)port->id, (unsigned)port->device,
                              direction, state, assignment);
    if (size < 0 || (size_t)size >= sizeof record ||
        !write_bytes(write, context, record, (size_t)size) ||
        !write_quoted_name(write, context, port->name)) {
        return false;
    }
    return write_record(write, context, "", 0);
}

static gridpico_result write_inventory(gridpico_cli_frontend *frontend,
                                       gridpico_cli_write_fn write, void *context)
{
    gridpico_patch_snapshot *snapshot = &frontend->snapshot_scratch;
    const gridpico_result result = frontend->read_snapshot(frontend->session_context, snapshot);
    if (result != GRIDPICO_OK) {
        return result;
    }
    if (snapshot->inventory.device_count > GRIDPICO_PATCH_MAX_DEVICES ||
        snapshot->inventory.port_count > GRIDPICO_PATCH_MAX_PORTS) {
        return GRIDPICO_CAPACITY;
    }
    for (size_t p = 0; p < snapshot->inventory.port_count; ++p) {
        if (find_device_index(&snapshot->inventory, snapshot->inventory.ports[p].device) < 0) {
            return GRIDPICO_INVALID;
        }
    }
    gridpico_device_color colors[GRIDPICO_PATCH_MAX_DEVICES] = {{0}};
    for (size_t i = 0; i < snapshot->inventory.device_count; ++i) {
        if (frontend->read_device_color != NULL) {
            const gridpico_result color_result = frontend->read_device_color(
                frontend->session_context, snapshot->inventory.devices[i].id, &colors[i]);
            if (color_result != GRIDPICO_OK) return color_result;
        }
    }
    gridpico_apc_patch_snapshot *apc = frontend->read_apc_patch == NULL
                                          ? NULL : frontend->apc_patch_scratch;
    if (frontend->read_apc_patch != NULL) {
        if (apc == NULL) return GRIDPICO_UNAVAILABLE;
        const gridpico_result apc_result = frontend->read_apc_patch(frontend->session_context, apc);
        if (apc_result != GRIDPICO_OK) return apc_result;
        if (apc->port_count > GRIDPICO_PATCH_MAX_PORTS) return GRIDPICO_CAPACITY;
    }
    if (frontend->read_device_color == NULL && apc == NULL) return GRIDPICO_UNAVAILABLE;
    for (size_t i = 0; i < snapshot->inventory.device_count; ++i) {
        const gridpico_patch_device *device = &snapshot->inventory.devices[i];
        gridpico_device_color unsupported_color = {0};
        const gridpico_device_color *color = frontend->read_device_color == NULL
                                                 ? &unsupported_color : &colors[i];
        if (frontend->read_device_color == NULL) {
            /* Pico has no color preference provider; expose that distinction. */
            char record[GRIDPICO_CLI_RECORD_BYTES];
            size_t name_length = 0;
            if (!bounded_name_length(device->name, &name_length)) return GRIDPICO_INVALID;
            const char *state = connection_name(device->state);
            if (state == NULL) return GRIDPICO_INVALID;
            int size = snprintf(record, sizeof record, "DEVICE %u %s - ",
                                (unsigned)device->id, state);
            if (size < 0 || (size_t)size >= sizeof record ||
                !write_bytes(write, context, record, (size_t)size) ||
                !write_quoted_name(write, context, device->name) ||
                !write_record(write, context, "", 0)) return GRIDPICO_UNAVAILABLE;
        } else if (!format_device_record(write, context, device, color)) {
            return GRIDPICO_INVALID;
        }
        for (size_t p = 0; p < snapshot->inventory.port_count; ++p) {
            const gridpico_patch_port *port = &snapshot->inventory.ports[p];
            if (port->device == device->id &&
                !format_port_record(write, context, snapshot, port, apc)) {
                return GRIDPICO_INVALID;
            }
        }
    }
    return GRIDPICO_OK;
}

static gridpico_result parse_command(const char *line, bool *inventory)
{
    if (line == NULL || inventory == NULL) {
        return GRIDPICO_INVALID;
    }
    size_t length = 0;
    while (length < GRIDPICO_CLI_LINE_BYTES && line[length] != '\0') {
        const unsigned char c = (unsigned char)line[length];
        if (c < 0x20 || c > 0x7e) {
            return GRIDPICO_INVALID;
        }
        ++length;
    }
    if (length == GRIDPICO_CLI_LINE_BYTES) {
        return GRIDPICO_CAPACITY;
    }
    if (length == sizeof("inventory") - 1 && memcmp(line, "inventory", length) == 0) {
        *inventory = true;
        return GRIDPICO_OK;
    }
    return GRIDPICO_INVALID;
}

static bool decimal_device_id(const char *text, size_t size, gridpico_device_id *id)
{
    if (size == 0) {
        return false;
    }
    unsigned value = 0;
    for (size_t i = 0; i < size; ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
        const unsigned digit = (unsigned)(text[i] - '0');
        if (value > (UINT16_MAX - digit) / 10u) {
            return false;
        }
        value = value * 10u + digit;
    }
    if (value == 0) {
        return false;
    }
    *id = (gridpico_device_id)value;
    return true;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static gridpico_result parse_color(const char *text, gridpico_rgb8 *rgb)
{
    if (text == NULL || strlen(text) != 7 || text[0] != '#') {
        return GRIDPICO_INVALID;
    }
    uint8_t components[3];
    for (size_t i = 0; i < 3; ++i) {
        const int high = hex_value(text[1 + i * 2]);
        const int low = hex_value(text[2 + i * 2]);
        if (high < 0 || low < 0) {
            return GRIDPICO_INVALID;
        }
        components[i] = (uint8_t)(high * 16 + low);
    }
    *rgb = (gridpico_rgb8){components[0], components[1], components[2]};
    return GRIDPICO_OK;
}

static gridpico_result read_color(gridpico_cli_frontend *frontend,
                                  gridpico_device_id id,
                                  gridpico_device_color *color)
{
    if (frontend->read_device_color == NULL) {
        return GRIDPICO_UNAVAILABLE;
    }
    return frontend->read_device_color(frontend->session_context, id, color);
}

static gridpico_result write_color_record(gridpico_cli_write_fn write, void *context,
                                          gridpico_device_id id,
                                          const gridpico_device_color *color)
{
    char record[32];
    int size;
    if (color->is_set) {
        size = snprintf(record, sizeof record, "COLOR %u #%02X%02X%02X",
                        (unsigned)id, color->rgb.red, color->rgb.green, color->rgb.blue);
    } else {
        size = snprintf(record, sizeof record, "COLOR %u unset", (unsigned)id);
    }
    if (size < 0 || (size_t)size >= sizeof record) {
        return GRIDPICO_CAPACITY;
    }
    return write_record(write, context, record, (size_t)size) ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static gridpico_result execute_color(gridpico_cli_frontend *frontend, const char *line,
                                     gridpico_cli_write_fn write, void *context)
{
    if (strncmp(line, "color get ", 10) == 0) {
        const char *id_text = line + 10;
        gridpico_device_id id;
        if (!decimal_device_id(id_text, strlen(id_text), &id)) {
            return GRIDPICO_INVALID;
        }
        gridpico_device_color color = {0};
        const gridpico_result result = read_color(frontend, id, &color);
        return result == GRIDPICO_OK ? write_color_record(write, context, id, &color) : result;
    }
    if (strncmp(line, "color set ", 10) == 0) {
        const char *id_text = line + 10;
        const char *space = strchr(id_text, ' ');
        if (space == NULL || strchr(space + 1, ' ') != NULL) {
            return GRIDPICO_INVALID;
        }
        gridpico_device_id id;
        if (!decimal_device_id(id_text, (size_t)(space - id_text), &id)) {
            return GRIDPICO_INVALID;
        }
        gridpico_rgb8 rgb;
        gridpico_result result = parse_color(space + 1, &rgb);
        if (result != GRIDPICO_OK) {
            return result;
        }
        if (frontend->set_device_color == NULL || frontend->read_device_color == NULL) {
            return GRIDPICO_UNAVAILABLE;
        }
        result = frontend->set_device_color(frontend->session_context, id, rgb);
        if (result != GRIDPICO_OK) {
            return result;
        }
        gridpico_device_color color = {0};
        result = read_color(frontend, id, &color);
        return result == GRIDPICO_OK ? write_color_record(write, context, id, &color) : result;
    }
    return GRIDPICO_INVALID;
}

static const char *result_name(gridpico_result result)
{
    switch (result) {
    case GRIDPICO_INVALID: return "INVALID";
    case GRIDPICO_CAPACITY: return "CAPACITY";
    case GRIDPICO_UNAVAILABLE: return "UNAVAILABLE";
    case GRIDPICO_OK: return "OK";
    }
    return "INVALID";
}

static gridpico_result execute_status(gridpico_cli_frontend *frontend,
                                      gridpico_cli_write_fn write, void *context)
{
    gridpico_patch_snapshot *snapshot = &frontend->snapshot_scratch;
    const gridpico_result result = frontend->read_snapshot(frontend->session_context, snapshot);
    if (result != GRIDPICO_OK) return result;
    if (snapshot->inventory.device_count > GRIDPICO_PATCH_MAX_DEVICES ||
        snapshot->inventory.port_count > GRIDPICO_PATCH_MAX_PORTS) return GRIDPICO_CAPACITY;
    unsigned active = 0;
    unsigned pending = 0;
    gridpico_revision revision = snapshot->revision;
    if (frontend->read_apc_patch != NULL) {
        if (frontend->apc_patch_scratch == NULL) return GRIDPICO_UNAVAILABLE;
        const gridpico_result apc_result = frontend->read_apc_patch(
            frontend->session_context, frontend->apc_patch_scratch);
        if (apc_result != GRIDPICO_OK) return apc_result;
        const gridpico_apc_patch_snapshot *apc = frontend->apc_patch_scratch;
        if (apc->port_count > GRIDPICO_PATCH_MAX_PORTS) return GRIDPICO_CAPACITY;
        revision = apc->graph_revision;
        for (size_t row = 0; row < GRIDPICO_PATCH_SOURCE_ROWS; ++row) {
            for (size_t column = 0; column < GRIDPICO_PATCH_DESTINATION_COLUMNS; ++column) {
                if (apc->cells[row][column].state == GRIDPICO_PATCH_ROUTE_ACTIVE) ++active;
                else if (apc->cells[row][column].state == GRIDPICO_PATCH_ROUTE_PENDING) ++pending;
            }
        }
    } else {
        for (size_t row = 0; row < GRIDPICO_PATCH_SOURCE_ROWS; ++row) {
            for (size_t column = 0; column < GRIDPICO_PATCH_DESTINATION_COLUMNS; ++column) {
                if (snapshot->routes[row][column] == GRIDPICO_PATCH_ROUTE_ACTIVE) ++active;
                else if (snapshot->routes[row][column] == GRIDPICO_PATCH_ROUTE_PENDING) ++pending;
            }
        }
    }
    char record[GRIDPICO_CLI_RECORD_BYTES];
    const int size = snprintf(record, sizeof record, "STATUS %llu %zu %zu %u %u",
                              (unsigned long long)revision,
                              snapshot->inventory.device_count, snapshot->inventory.port_count,
                              active, pending);
    if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
    return write_record(write, context, record, (size_t)size) ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static gridpico_result execute_logs(gridpico_cli_frontend *frontend,
                                    gridpico_cli_write_fn write, void *context)
{
    if (frontend->read_logs == NULL) return GRIDPICO_UNAVAILABLE;
    gridpico_diagnostic_log_entry rows[GRIDPICO_DIAGNOSTIC_LOG_ROWS];
    const size_t count = frontend->read_logs(frontend->log_context, rows,
                                              GRIDPICO_DIAGNOSTIC_LOG_ROWS);
    if (count > GRIDPICO_DIAGNOSTIC_LOG_ROWS) return GRIDPICO_CAPACITY;
    for (size_t i = 0; i < count; ++i) {
        char record[GRIDPICO_CLI_RECORD_BYTES];
        int size = -1;
        const gridpico_diagnostic_log_entry *row = &rows[i];
        if (row->kind == GRIDPICO_DIAGNOSTIC_PORT_STATE) {
            const char *state = connection_name(row->detail.state);
            if (state == NULL) return GRIDPICO_INVALID;
            size = snprintf(record, sizeof record, "LOG %llu PORT %u %s",
                            (unsigned long long)row->sequence, (unsigned)row->port, state);
        } else if (row->kind == GRIDPICO_DIAGNOSTIC_ROUTE_ERROR ||
                   row->kind == GRIDPICO_DIAGNOSTIC_NOTE_ERROR) {
            if (row->detail.error == GRIDPICO_OK) return GRIDPICO_INVALID;
            const char *kind = row->kind == GRIDPICO_DIAGNOSTIC_ROUTE_ERROR
                                   ? "ROUTE_ERROR" : "NOTE_ERROR";
            size = snprintf(record, sizeof record, "LOG %llu %s %u %s",
                            (unsigned long long)row->sequence, kind, (unsigned)row->port,
                            result_name(row->detail.error));
        } else {
            return GRIDPICO_INVALID;
        }
        if (size < 0 || (size_t)size >= sizeof record ||
            !write_record(write, context, record, (size_t)size)) return GRIDPICO_CAPACITY;
    }
    return GRIDPICO_OK;
}

static const char *local_mode_name(gridpico_local_route_mode mode)
{
    switch (mode) {
    case GRIDPICO_LOCAL_MANAGED: return "MANAGED";
    case GRIDPICO_LOCAL_RAW: return "RAW";
    }
    return NULL;
}

static const char *local_route_state_name(gridpico_patch_route_state state)
{
    switch (state) {
    case GRIDPICO_PATCH_ROUTE_OFF: return "OFF";
    case GRIDPICO_PATCH_ROUTE_PENDING: return "PENDING";
    case GRIDPICO_PATCH_ROUTE_ACTIVE: return "ACTIVE";
    }
    return NULL;
}

static bool parse_local_route_command(const char *line, gridpico_local_route *route,
                                     bool *has_enabled, bool *enabled)
{
    char command[GRIDPICO_CLI_LINE_BYTES];
    const size_t length = strlen(line);
    if (length >= sizeof command) return false;
    memcpy(command, line, length + 1);

    char *tokens[5];
    size_t count = 0;
    char *cursor = command;
    while (*cursor != '\0') {
        if (*cursor == ' ' || count == sizeof tokens / sizeof tokens[0]) return false;
        tokens[count++] = cursor;
        char *space = strchr(cursor, ' ');
        if (space == NULL) break;
        *space = '\0';
        cursor = space + 1;
        if (*cursor == '\0' || *cursor == ' ') return false;
    }
    if ((count != 4 && count != 5) || strcmp(tokens[0], "route") != 0) return false;

    gridpico_device_id source;
    gridpico_device_id destination;
    if (!decimal_device_id(tokens[1], strlen(tokens[1]), &source) ||
        !decimal_device_id(tokens[2], strlen(tokens[2]), &destination)) {
        return false;
    }
    if (strcmp(tokens[3], "managed") == 0) route->mode = GRIDPICO_LOCAL_MANAGED;
    else if (strcmp(tokens[3], "raw") == 0) route->mode = GRIDPICO_LOCAL_RAW;
    else return false;
    route->source = source;
    route->destination = destination;

    *has_enabled = count == 5;
    if (count == 5) {
        if (strcmp(tokens[4], "on") == 0) *enabled = true;
        else if (strcmp(tokens[4], "off") == 0) *enabled = false;
        else return false;
    }
    return true;
}

static gridpico_result write_local_route_record(gridpico_cli_write_fn write, void *context,
                                                const gridpico_local_route *route,
                                                const gridpico_local_route_status *status)
{
    const char *mode = local_mode_name(route->mode);
    const char *state = local_route_state_name(status->state);
    if (mode == NULL || state == NULL) return GRIDPICO_INVALID;

    char record[GRIDPICO_CLI_RECORD_BYTES];
    const int size = snprintf(record, sizeof record, "ROUTE %u %u %s %s",
                              (unsigned)route->source, (unsigned)route->destination,
                              mode, state);
    if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
    return write_record(write, context, record, (size_t)size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static gridpico_result execute_local_route(gridpico_cli_frontend *frontend, const char *line,
                                           gridpico_cli_write_fn write, void *context)
{
    gridpico_local_route route = {0};
    bool has_enabled = false;
    bool enabled = false;
    if (!parse_local_route_command(line, &route, &has_enabled, &enabled)) {
        return GRIDPICO_INVALID;
    }
    if (routing_pages_opted(frontend)) {
        if (!routing_pages_bound(frontend) ||
            frontend->routing_read_guarded_pair == NULL ||
            frontend->routing_read_route == NULL ||
            (has_enabled && frontend->routing_set_route == NULL))
            return GRIDPICO_UNAVAILABLE;
        gridpico_patch_routing_metadata *metadata = NULL;
        gridpico_result result = read_paged_routing_metadata(frontend, &metadata);
        if (result != GRIDPICO_OK) return result;
        gridpico_local_route_status status = {0};
        result = read_paged_route_status(frontend, metadata, &route, &status);
        if (result != GRIDPICO_OK) return result;
        if (has_enabled) {
            const gridpico_local_route_request request = {.route = route,
                                                          .enabled = enabled};
            result = frontend->routing_set_route(frontend->routing_context, &request);
            if (result != GRIDPICO_OK) return result;
            result = frontend->routing_read_route(frontend->routing_context, &route,
                                                  &status);
            if (result != GRIDPICO_OK) return result;
            if ((status.state != GRIDPICO_PATCH_ROUTE_OFF &&
                 status.state != GRIDPICO_PATCH_ROUTE_PENDING &&
                 status.state != GRIDPICO_PATCH_ROUTE_ACTIVE) || status.revision == 0)
                return GRIDPICO_INVALID;
        }
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
        human_reply_use_routing_metadata(write, context, metadata);
#endif
        result = write_local_route_record(write, context, &route, &status);
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
        human_reply_use_routing_metadata(write, context, NULL);
#endif
        return result;
    }
    const bool target_callbacks = frontend->routing_read_route != NULL ||
                                  frontend->routing_set_route != NULL ||
                                  frontend->routing_read != NULL;
    const gridpico_local_read_route_fn read_route = target_callbacks
        ? frontend->routing_read_route : frontend->read_local_route;
    const gridpico_local_set_route_fn set_route = target_callbacks
        ? frontend->routing_set_route : frontend->set_local_route;
    void *callback_context = target_callbacks ? frontend->routing_context
                                              : frontend->session_context;
    if (read_route == NULL || (has_enabled && set_route == NULL))
        return GRIDPICO_UNAVAILABLE;

    if (has_enabled) {
        const gridpico_local_route_request request = {.route = route, .enabled = enabled};
        const gridpico_result result = set_route(callback_context, &request);
        if (result != GRIDPICO_OK) return result;
    }

    gridpico_local_route_status status = {0};
    const gridpico_result result = read_route(callback_context, &route, &status);
    if (result != GRIDPICO_OK) return result;
    return write_local_route_record(write, context, &route, &status);
}

static bool parse_unsigned_decimal(const char *text, size_t size, uint64_t *value)
{
    if (text == NULL || value == NULL || size == 0) return false;
    uint64_t parsed = 0;
    for (size_t i = 0; i < size; ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        const uint64_t digit = (uint64_t)(text[i] - '0');
        if (parsed > (UINT64_MAX - digit) / 10u) return false;
        parsed = parsed * 10u + digit;
    }
    *value = parsed;
    return true;
}

typedef struct {
    gridpico_local_route route;
    bool enabled;
    gridpico_revision revision;
} guarded_route_command;

static bool parse_guarded_route_command(const char *line, guarded_route_command *command)
{
    if (line == NULL || command == NULL) return false;
    const size_t length = strlen(line);
    if (length == 0 || length >= GRIDPICO_CLI_LINE_BYTES) return false;
    char buffer[GRIDPICO_CLI_LINE_BYTES];
    memcpy(buffer, line, length + 1);
    char *tokens[7];
    size_t count = 0;
    char *cursor = buffer;
    while (*cursor != '\0') {
        if (*cursor == ' ' || count == sizeof tokens / sizeof tokens[0]) return false;
        tokens[count++] = cursor;
        char *space = strchr(cursor, ' ');
        if (space == NULL) break;
        *space = '\0';
        cursor = space + 1;
        if (*cursor == '\0' || *cursor == ' ') return false;
    }
    if (count != 7 || strcmp(tokens[0], "route") != 0 ||
        strcmp(tokens[3], "managed") != 0 || strcmp(tokens[5], "if") != 0) return false;

    gridpico_device_id source;
    gridpico_device_id destination;
    if (!decimal_device_id(tokens[1], strlen(tokens[1]), &source) ||
        !decimal_device_id(tokens[2], strlen(tokens[2]), &destination)) return false;
    if (strcmp(tokens[4], "on") == 0) command->enabled = true;
    else if (strcmp(tokens[4], "off") == 0) command->enabled = false;
    else return false;

    uint64_t revision;
    if (!parse_unsigned_decimal(tokens[6], strlen(tokens[6]), &revision) || revision == 0)
        return false;
    command->route = (gridpico_local_route){
        .source = source,
        .destination = destination,
        .mode = GRIDPICO_LOCAL_MANAGED,
    };
    command->revision = (gridpico_revision)revision;
    return true;
}

static bool parse_routing_command(const char *line, bool *continuation,
                                  gridpico_revision *revision, size_t *offset)
{
    if (strcmp(line, "routing") == 0) {
        *continuation = false;
        *revision = 0;
        *offset = 0;
        return true;
    }
    if (strncmp(line, "routing ", sizeof("routing ") - 1) != 0) return false;

    const char *revision_text = line + sizeof("routing ") - 1;
    const char *separator = strchr(revision_text, ' ');
    if (separator == NULL || separator == revision_text || separator[1] == '\0' ||
        separator[1] == ' ' || strchr(separator + 1, ' ') != NULL) return false;
    uint64_t parsed_revision;
    uint64_t parsed_offset;
    if (!parse_unsigned_decimal(revision_text, (size_t)(separator - revision_text),
                                &parsed_revision) || parsed_revision == 0 ||
        !parse_unsigned_decimal(separator + 1, strlen(separator + 1), &parsed_offset) ||
        parsed_offset > SIZE_MAX) return false;
    *continuation = true;
    *revision = (gridpico_revision)parsed_revision;
    *offset = (size_t)parsed_offset;
    return true;
}

static gridpico_result validate_local_routing_snapshot(
    const gridpico_local_routing_snapshot *snapshot)
{
    const gridpico_patch_inventory *inventory = &snapshot->graph.registry.inventory;
    if (inventory->device_count > GRIDPICO_PATCH_MAX_DEVICES ||
        inventory->port_count > GRIDPICO_PATCH_MAX_PORTS ||
        snapshot->graph.route_count > GRIDPICO_PATCH_MAX_BRANCHES) return GRIDPICO_CAPACITY;
    if (snapshot->revision == 0) return GRIDPICO_INVALID;

    for (size_t i = 0; i < inventory->device_count; ++i) {
        size_t name_length;
        if (inventory->devices[i].id == 0 ||
            !bounded_name_length(inventory->devices[i].name, &name_length) ||
            connection_name(inventory->devices[i].state) == NULL) return GRIDPICO_INVALID;
        for (size_t j = 0; j < i; ++j) {
            if (inventory->devices[j].id == inventory->devices[i].id) return GRIDPICO_INVALID;
        }
    }
    for (size_t i = 0; i < inventory->port_count; ++i) {
        const gridpico_patch_port *port = &inventory->ports[i];
        size_t name_length;
        if (port->id == 0 || !bounded_name_length(port->name, &name_length) ||
            connection_name(port->state) == NULL ||
            (port->direction != GRIDPICO_PATCH_INPUT &&
             port->direction != GRIDPICO_PATCH_OUTPUT) ||
            snapshot->graph.registry.port_capabilities[i] < GRIDPICO_LOCAL_PORT_MANAGED ||
            snapshot->graph.registry.port_capabilities[i] > GRIDPICO_LOCAL_PORT_PANEL ||
            snapshot->availability[i] < GRIDPICO_LOCAL_UNAVAILABLE ||
            snapshot->availability[i] > GRIDPICO_LOCAL_IN_USE ||
            find_device_index(inventory, port->device) < 0) return GRIDPICO_INVALID;
        for (size_t j = 0; j < i; ++j) {
            if (inventory->ports[j].id == port->id) return GRIDPICO_INVALID;
        }
    }
    for (size_t i = 0; i < snapshot->graph.route_count; ++i) {
        const gridpico_local_enabled_route *route = &snapshot->graph.routes[i];
        if (route->state != GRIDPICO_PATCH_ROUTE_PENDING &&
            route->state != GRIDPICO_PATCH_ROUTE_ACTIVE) return GRIDPICO_INVALID;
        if (route->route.mode != GRIDPICO_LOCAL_MANAGED &&
            route->route.mode != GRIDPICO_LOCAL_RAW) return GRIDPICO_INVALID;
    }
    return GRIDPICO_OK;
}

static int compare_local_routes(const gridpico_local_enabled_route *left,
                                const gridpico_local_enabled_route *right);

static gridpico_result validate_routing_metadata(
    const gridpico_patch_routing_metadata *metadata)
{
    if (metadata == NULL || metadata->revision == 0 || metadata->graph.revision == 0)
        return GRIDPICO_INVALID;
    const gridpico_local_registry *registry = &metadata->graph.registry;
    const gridpico_patch_inventory *inventory = &registry->inventory;
    if (inventory->device_count > GRIDPICO_PATCH_MAX_DEVICES ||
        inventory->port_count > GRIDPICO_PATCH_MAX_PORTS)
        return GRIDPICO_CAPACITY;

    for (size_t i = 0; i < inventory->device_count; ++i) {
        size_t name_length;
        if (inventory->devices[i].id == 0 ||
            !bounded_name_length(inventory->devices[i].name, &name_length) ||
            connection_name(inventory->devices[i].state) == NULL) return GRIDPICO_INVALID;
        for (size_t j = 0; j < i; ++j) {
            if (inventory->devices[j].id == inventory->devices[i].id)
                return GRIDPICO_INVALID;
        }
    }
    for (size_t i = 0; i < inventory->port_count; ++i) {
        const gridpico_patch_port *port = &inventory->ports[i];
        size_t name_length;
        if (port->id == 0 || !bounded_name_length(port->name, &name_length) ||
            connection_name(port->state) == NULL ||
            (port->direction != GRIDPICO_PATCH_INPUT &&
             port->direction != GRIDPICO_PATCH_OUTPUT) ||
            registry->port_capabilities[i] < GRIDPICO_LOCAL_PORT_MANAGED ||
            registry->port_capabilities[i] > GRIDPICO_LOCAL_PORT_PANEL ||
            metadata->availability[i] < GRIDPICO_LOCAL_UNAVAILABLE ||
            metadata->availability[i] > GRIDPICO_LOCAL_IN_USE ||
            find_device_index(inventory, port->device) < 0) return GRIDPICO_INVALID;
        for (size_t j = 0; j < i; ++j) {
            if (inventory->ports[j].id == port->id) return GRIDPICO_INVALID;
        }
    }

    /* Selected pages can represent every eligible visible directed pair.
     * Bound the count by the validated roster and mode capabilities, not the
     * fixed legacy route-vector extent. The nested scan is at most 36 x 36.
     */
    size_t eligible_pairs = 0;
    for (size_t source_index = 0; source_index < inventory->port_count;
         ++source_index) {
        const gridpico_patch_port *source = &inventory->ports[source_index];
        const gridpico_local_port_capability source_capability =
            registry->port_capabilities[source_index];
        if (source->direction != GRIDPICO_PATCH_INPUT ||
            (source_capability != GRIDPICO_LOCAL_PORT_RAW &&
             (source_capability != GRIDPICO_LOCAL_PORT_MANAGED ||
              !source->patch_eligible)))
            continue;
        for (size_t destination_index = 0;
             destination_index < inventory->port_count; ++destination_index) {
            const gridpico_patch_port *destination =
                &inventory->ports[destination_index];
            if (destination->direction != GRIDPICO_PATCH_OUTPUT ||
                registry->port_capabilities[destination_index] != source_capability ||
                (source_capability == GRIDPICO_LOCAL_PORT_MANAGED &&
                 !destination->patch_eligible))
                continue;
            ++eligible_pairs;
        }
    }
    if (metadata->graph.enabled_count > eligible_pairs) return GRIDPICO_INVALID;
    return GRIDPICO_OK;
}

static bool compatible_metadata_route(const gridpico_patch_routing_metadata *metadata,
                                      const gridpico_local_route *route)
{
    const gridpico_local_registry *registry = &metadata->graph.registry;
    const gridpico_patch_inventory *inventory = &registry->inventory;
    const gridpico_patch_port *source = NULL;
    const gridpico_patch_port *destination = NULL;
    size_t source_index = 0;
    size_t destination_index = 0;
    for (size_t i = 0; i < inventory->port_count; ++i) {
        if (inventory->ports[i].id == route->source) {
            source = &inventory->ports[i];
            source_index = i;
        }
        if (inventory->ports[i].id == route->destination) {
            destination = &inventory->ports[i];
            destination_index = i;
        }
    }
    if (source == NULL || destination == NULL ||
        source->direction != GRIDPICO_PATCH_INPUT ||
        destination->direction != GRIDPICO_PATCH_OUTPUT) return false;
    const gridpico_local_port_capability expected = route->mode == GRIDPICO_LOCAL_MANAGED
        ? GRIDPICO_LOCAL_PORT_MANAGED : GRIDPICO_LOCAL_PORT_RAW;
    return registry->port_capabilities[source_index] == expected &&
           registry->port_capabilities[destination_index] == expected &&
           (route->mode != GRIDPICO_LOCAL_MANAGED ||
            (source->patch_eligible && destination->patch_eligible));
}

static gridpico_result validate_routing_page(const gridpico_patch_routing_page *page,
                                             gridpico_revision expected_revision,
                                             size_t offset)
{
    if (page == NULL || (expected_revision == 0 && offset != 0)) return GRIDPICO_INVALID;
    const gridpico_result metadata_result = validate_routing_metadata(&page->metadata);
    if (metadata_result != GRIDPICO_OK) return metadata_result;
    if (expected_revision != 0 && page->metadata.revision != expected_revision)
        return GRIDPICO_UNAVAILABLE;

    const gridpico_patch_inventory *inventory =
        &page->metadata.graph.registry.inventory;
    const size_t roster = inventory->device_count + inventory->port_count;
    const size_t total = roster + page->metadata.graph.enabled_count;
    if (offset > total) return GRIDPICO_INVALID;
    const size_t expected_count = total - offset < GRIDPICO_LOCAL_ROUTING_PAGE_RECORDS
                                      ? total - offset : GRIDPICO_LOCAL_ROUTING_PAGE_RECORDS;
    const size_t next = offset + expected_count;
    const size_t route_start = offset > roster ? offset : roster;
    const size_t expected_routes = next > route_start ? next - route_start : 0;
    if (page->record_count != expected_count || page->next_offset != next ||
        page->route_count != expected_routes ||
        page->route_count > GRIDPICO_LOCAL_ROUTING_PAGE_RECORDS) return GRIDPICO_INVALID;

    for (size_t i = 0; i < page->route_count; ++i) {
        const gridpico_local_enabled_route *entry = &page->routes[i];
        if ((entry->state != GRIDPICO_PATCH_ROUTE_PENDING &&
             entry->state != GRIDPICO_PATCH_ROUTE_ACTIVE) ||
            (entry->route.mode != GRIDPICO_LOCAL_MANAGED &&
             entry->route.mode != GRIDPICO_LOCAL_RAW) ||
            !compatible_metadata_route(&page->metadata, &entry->route) ||
            (i != 0 && compare_local_routes(&page->routes[i - 1], entry) >= 0))
            return GRIDPICO_INVALID;
    }
    return GRIDPICO_OK;
}

static bool routing_pages_bound(const gridpico_cli_frontend *frontend)
{
    return frontend->routing_read_metadata != NULL &&
           frontend->routing_read_page != NULL &&
           frontend->routing_page_scratch != NULL;
}

static bool routing_pages_opted(const gridpico_cli_frontend *frontend)
{
    return frontend->routing_read_metadata != NULL ||
           frontend->routing_read_page != NULL ||
           frontend->routing_read_guarded_pair != NULL ||
           frontend->routing_page_scratch != NULL;
}

static gridpico_result read_paged_routing_metadata(
    gridpico_cli_frontend *frontend, gridpico_patch_routing_metadata **out)
{
    if (!routing_pages_bound(frontend) || frontend->routing_read_metadata == NULL ||
        out == NULL) return GRIDPICO_UNAVAILABLE;
    gridpico_patch_routing_page *page = frontend->routing_page_scratch;
    const gridpico_result result = frontend->routing_read_metadata(
        frontend->routing_context, &page->metadata);
    if (result != GRIDPICO_OK) return result;
    const gridpico_result validation = validate_routing_metadata(&page->metadata);
    if (validation != GRIDPICO_OK) return validation;
    *out = &page->metadata;
    return GRIDPICO_OK;
}

static gridpico_result read_paged_route_status(
    gridpico_cli_frontend *frontend, const gridpico_patch_routing_metadata *metadata,
    const gridpico_local_route *route, gridpico_local_route_status *status)
{
    if (frontend->routing_read_guarded_pair == NULL) return GRIDPICO_UNAVAILABLE;
    if (route == NULL || status == NULL ||
        (route->mode != GRIDPICO_LOCAL_MANAGED && route->mode != GRIDPICO_LOCAL_RAW) ||
        !compatible_metadata_route(metadata, route)) return GRIDPICO_INVALID;
    gridpico_local_route_status value = {0};
    const gridpico_result result = frontend->routing_read_guarded_pair(
        frontend->routing_context, metadata->revision, route, &value);
    if (result != GRIDPICO_OK) return result;
    if (value.revision != metadata->graph.revision ||
        (value.state != GRIDPICO_PATCH_ROUTE_OFF &&
         value.state != GRIDPICO_PATCH_ROUTE_PENDING &&
         value.state != GRIDPICO_PATCH_ROUTE_ACTIVE)) return GRIDPICO_INVALID;
    *status = value;
    return GRIDPICO_OK;
}

static int compare_local_routes(const gridpico_local_enabled_route *left,
                                const gridpico_local_enabled_route *right)
{
    if (left->route.source != right->route.source)
        return left->route.source < right->route.source ? -1 : 1;
    if (left->route.destination != right->route.destination)
        return left->route.destination < right->route.destination ? -1 : 1;
    if (left->route.mode != right->route.mode)
        return left->route.mode < right->route.mode ? -1 : 1;
    return 0;
}

static bool compatible_enabled_route(const gridpico_local_routing_snapshot *snapshot,
                                     const gridpico_local_route *route)
{
    const gridpico_patch_inventory *inventory = &snapshot->graph.registry.inventory;
    const gridpico_patch_port *source = NULL;
    const gridpico_patch_port *destination = NULL;
    size_t source_index = 0;
    size_t destination_index = 0;
    for (size_t i = 0; i < inventory->port_count; ++i) {
        if (inventory->ports[i].id == route->source) {
            source = &inventory->ports[i];
            source_index = i;
        }
        if (inventory->ports[i].id == route->destination) {
            destination = &inventory->ports[i];
            destination_index = i;
        }
    }
    if (source == NULL || destination == NULL ||
        source->direction != GRIDPICO_PATCH_INPUT ||
        destination->direction != GRIDPICO_PATCH_OUTPUT) return false;
    const gridpico_local_port_capability expected = route->mode == GRIDPICO_LOCAL_MANAGED
        ? GRIDPICO_LOCAL_PORT_MANAGED : GRIDPICO_LOCAL_PORT_RAW;
    return snapshot->graph.registry.port_capabilities[source_index] == expected &&
           snapshot->graph.registry.port_capabilities[destination_index] == expected;
}

static gridpico_result execute_guarded_route(gridpico_cli_frontend *frontend, const char *line,
                                            gridpico_cli_write_fn write, void *context)
{
    guarded_route_command command;
    if (!parse_guarded_route_command(line, &command)) return GRIDPICO_INVALID;
    if (routing_pages_opted(frontend)) {
        if (!routing_pages_bound(frontend) ||
            frontend->routing_read_guarded_pair == NULL ||
            frontend->routing_read_route == NULL ||
            frontend->routing_set_route == NULL) return GRIDPICO_UNAVAILABLE;
        gridpico_patch_routing_metadata *metadata = NULL;
        gridpico_result result = read_paged_routing_metadata(frontend, &metadata);
        if (result != GRIDPICO_OK) return result;
        if (metadata->revision != command.revision) return GRIDPICO_UNAVAILABLE;
        gridpico_local_route_status guarded_status = {0};
        result = read_paged_route_status(frontend, metadata, &command.route,
                                         &guarded_status);
        if (result != GRIDPICO_OK) return result;
        const gridpico_local_route_request request = {
            .route = command.route,
            .enabled = command.enabled,
        };
        result = frontend->routing_set_route(frontend->routing_context, &request);
        if (result != GRIDPICO_OK) return result;
        gridpico_local_route_status status = {0};
        result = frontend->routing_read_route(frontend->routing_context,
                                              &command.route, &status);
        if (result != GRIDPICO_OK) return result;
        if ((status.state != GRIDPICO_PATCH_ROUTE_OFF &&
             status.state != GRIDPICO_PATCH_ROUTE_PENDING &&
             status.state != GRIDPICO_PATCH_ROUTE_ACTIVE) || status.revision == 0)
            return GRIDPICO_INVALID;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
        human_reply_use_routing_metadata(write, context, metadata);
#endif
        result = write_local_route_record(write, context, &command.route, &status);
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
        human_reply_use_routing_metadata(write, context, NULL);
#endif
        return result;
    }
    if (frontend->routing_read == NULL || frontend->routing_read_route == NULL ||
        frontend->routing_set_route == NULL || frontend->routing_scratch == NULL)
        return GRIDPICO_UNAVAILABLE;

    gridpico_local_routing_snapshot *snapshot = frontend->routing_scratch;
    const gridpico_result result = frontend->routing_read(frontend->routing_context, snapshot);
    if (result != GRIDPICO_OK) return result;
    const gridpico_result validation = validate_local_routing_snapshot(snapshot);
    if (validation != GRIDPICO_OK) return validation;
    if (snapshot->revision != command.revision) return GRIDPICO_UNAVAILABLE;
    if (!compatible_enabled_route(snapshot, &command.route)) return GRIDPICO_INVALID;

    const gridpico_local_route_request request = {
        .route = command.route,
        .enabled = command.enabled,
    };
    const gridpico_result set_result = frontend->routing_set_route(
        frontend->routing_context, &request);
    if (set_result != GRIDPICO_OK) return set_result;

    gridpico_local_route_status status = {0};
    const gridpico_result read_result = frontend->routing_read_route(
        frontend->routing_context, &command.route, &status);
    if (read_result != GRIDPICO_OK) return read_result;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    human_reply_use_routing_snapshot(write, context, snapshot);
#endif
    return write_local_route_record(write, context, &command.route, &status);
}

typedef struct {
    char bytes[GRIDPICO_LOCAL_ROUTING_RECORD_BYTES];
    size_t size;
    bool valid;
} bounded_routing_record;

static void routing_record_append(void *context, const char *bytes, size_t size)
{
    bounded_routing_record *record = context;
    if (!record->valid || size > sizeof record->bytes - record->size) {
        record->valid = false;
        return;
    }
    memcpy(record->bytes + record->size, bytes, size);
    record->size += size;
}

static gridpico_result write_routing_named_record(gridpico_cli_write_fn write, void *context,
                                                  const char *prefix,
                                                  const char name[GRIDPICO_PATCH_NAME_BYTES])
{
    bounded_routing_record record = {.valid = true};
    const int size = snprintf(record.bytes, sizeof record.bytes - 2, "%s", prefix);
    if (size < 0 || (size_t)size >= sizeof record.bytes - 2) return GRIDPICO_CAPACITY;
    record.size = (size_t)size;
    if (!record.valid || !write_quoted_name(routing_record_append, &record, name) ||
        !record.valid) return GRIDPICO_CAPACITY;
    routing_record_append(&record, "\r\n", 2);
    if (!record.valid || !write_bytes(write, context, record.bytes, record.size))
        return GRIDPICO_UNAVAILABLE;
    return GRIDPICO_OK;
}

static const char *routing_capability_name(gridpico_local_port_capability capability)
{
    switch (capability) {
    case GRIDPICO_LOCAL_PORT_MANAGED: return "managed";
    case GRIDPICO_LOCAL_PORT_RAW: return "raw";
    case GRIDPICO_LOCAL_PORT_PANEL: return "panel";
    }
    return NULL;
}

static const char *routing_availability_name(gridpico_local_port_availability availability)
{
    switch (availability) {
    case GRIDPICO_LOCAL_FREE: return "free";
    case GRIDPICO_LOCAL_IN_USE: return "in-use";
    case GRIDPICO_LOCAL_UNAVAILABLE: return "unavailable";
    }
    return NULL;
}

static gridpico_result write_routing_device(gridpico_cli_write_fn write, void *context,
                                            const gridpico_local_routing_snapshot *snapshot,
                                            size_t index)
{
    const gridpico_patch_device *device = &snapshot->graph.registry.inventory.devices[index];
    const gridpico_device_color *color = &snapshot->colors[index];
    char prefix[80];
    if (color->is_set) {
        const int size = snprintf(prefix, sizeof prefix, "DEVICE %u %s #%02X%02X%02X ",
                                  (unsigned)device->id, connection_name(device->state),
                                  color->rgb.red, color->rgb.green, color->rgb.blue);
        if (size < 0 || (size_t)size >= sizeof prefix) return GRIDPICO_CAPACITY;
    } else {
        const int size = snprintf(prefix, sizeof prefix, "DEVICE %u %s unset ",
                                  (unsigned)device->id, connection_name(device->state));
        if (size < 0 || (size_t)size >= sizeof prefix) return GRIDPICO_CAPACITY;
    }
    return write_routing_named_record(write, context, prefix, device->name);
}

static gridpico_result write_routing_port(gridpico_cli_write_fn write, void *context,
                                          const gridpico_local_routing_snapshot *snapshot,
                                          size_t index)
{
    const gridpico_patch_port *port = &snapshot->graph.registry.inventory.ports[index];
    const char *direction = port->direction == GRIDPICO_PATCH_INPUT ? "in" : "out";
    const char *capability = routing_capability_name(
        snapshot->graph.registry.port_capabilities[index]);
    const char *availability = routing_availability_name(snapshot->availability[index]);
    if (capability == NULL || availability == NULL) return GRIDPICO_INVALID;
    char prefix[96];
    const int size = snprintf(prefix, sizeof prefix, "BINDING %u %u %s %s %s ",
                              (unsigned)port->id, (unsigned)port->device, direction,
                              capability, availability);
    if (size < 0 || (size_t)size >= sizeof prefix) return GRIDPICO_CAPACITY;
    return write_routing_named_record(write, context, prefix, port->name);
}

static gridpico_result write_routing_metadata_device(
    gridpico_cli_write_fn write, void *context,
    const gridpico_patch_routing_metadata *metadata, size_t index)
{
    const gridpico_patch_inventory *inventory = &metadata->graph.registry.inventory;
    const gridpico_patch_device *device = &inventory->devices[index];
    const gridpico_device_color *color = &metadata->colors[index];
    char prefix[80];
    const int size = color->is_set
        ? snprintf(prefix, sizeof prefix, "DEVICE %u %s #%02X%02X%02X ",
                   (unsigned)device->id, connection_name(device->state),
                   color->rgb.red, color->rgb.green, color->rgb.blue)
        : snprintf(prefix, sizeof prefix, "DEVICE %u %s unset ",
                   (unsigned)device->id, connection_name(device->state));
    if (size < 0 || (size_t)size >= sizeof prefix) return GRIDPICO_CAPACITY;
    return write_routing_named_record(write, context, prefix, device->name);
}

static gridpico_result write_routing_metadata_port(
    gridpico_cli_write_fn write, void *context,
    const gridpico_patch_routing_metadata *metadata, size_t index)
{
    const gridpico_patch_inventory *inventory = &metadata->graph.registry.inventory;
    const gridpico_patch_port *port = &inventory->ports[index];
    const char *direction = port->direction == GRIDPICO_PATCH_INPUT ? "in" : "out";
    const char *capability = routing_capability_name(
        metadata->graph.registry.port_capabilities[index]);
    const char *availability = routing_availability_name(metadata->availability[index]);
    if (capability == NULL || availability == NULL) return GRIDPICO_INVALID;
    char prefix[96];
    const int size = snprintf(prefix, sizeof prefix, "BINDING %u %u %s %s %s ",
                              (unsigned)port->id, (unsigned)port->device, direction,
                              capability, availability);
    if (size < 0 || (size_t)size >= sizeof prefix) return GRIDPICO_CAPACITY;
    return write_routing_named_record(write, context, prefix, port->name);
}

static void routing_page_preflight_write(void *context, const char *bytes, size_t size)
{
    bounded_routing_record *record = context;
    if (!record->valid || size > sizeof record->bytes - record->size) {
        record->valid = false;
        return;
    }
    memcpy(record->bytes + record->size, bytes, size);
    record->size += size;
}

static gridpico_result routing_page_preflight_record(
    const gridpico_patch_routing_page *page, size_t page_offset,
    size_t record_index, gridpico_cli_write_fn write, void *context)
{
    const gridpico_patch_inventory *inventory =
        &page->metadata.graph.registry.inventory;
    const size_t offset = record_index;
    if (offset < inventory->device_count) {
        return write_routing_metadata_device(write, context,
                                             &page->metadata, offset);
    }
    if (offset < inventory->device_count + inventory->port_count) {
        return write_routing_metadata_port(write, context,
                                          &page->metadata,
                                          offset - inventory->device_count);
    }
    const size_t route_start = inventory->device_count + inventory->port_count;
    const size_t route_page_start = page_offset > route_start ? page_offset : route_start;
    const size_t route_index = record_index - route_page_start;
    if (route_index >= page->route_count) return GRIDPICO_INVALID;
    return write_routing_route(write, context, &page->routes[route_index]);
}

static gridpico_result preflight_paged_routing_reply(
    const gridpico_patch_routing_page *page, size_t offset)
{
    bounded_routing_record preflight = {.valid = true};
    const size_t next = page->next_offset;
    const size_t total = page->metadata.graph.registry.inventory.device_count +
                         page->metadata.graph.registry.inventory.port_count +
                         page->metadata.graph.enabled_count;
    gridpico_result result = write_routing_header(routing_page_preflight_write,
                                                   &preflight, page->metadata.revision,
                                                   next, next == total);
    if (result != GRIDPICO_OK) return result;
    if (!preflight.valid || preflight.size > GRIDPICO_LOCAL_ROUTING_RECORD_BYTES)
        return GRIDPICO_CAPACITY;
    for (size_t i = 0; i < page->record_count; ++i) {
        preflight.size = 0;
        preflight.valid = true;
        result = routing_page_preflight_record(page, offset, offset + i,
                                               routing_page_preflight_write,
                                               &preflight);
        if (result != GRIDPICO_OK) return result;
        if (!preflight.valid || preflight.size > GRIDPICO_LOCAL_ROUTING_RECORD_BYTES)
            return GRIDPICO_CAPACITY;
    }
    return GRIDPICO_OK;
}

static gridpico_result write_routing_paged_page(
    const gridpico_patch_routing_page *page, gridpico_revision expected_revision,
    size_t offset,
    gridpico_cli_write_fn write, void *context)
{
    const gridpico_result validation = validate_routing_page(page, expected_revision,
                                                              offset);
    if (validation != GRIDPICO_OK) return validation;
    const gridpico_result preflight = preflight_paged_routing_reply(page, offset);
    if (preflight != GRIDPICO_OK) return preflight;

#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    human_reply_use_routing_metadata(write, context, &page->metadata);
#endif
    const size_t total = page->metadata.graph.registry.inventory.device_count +
                         page->metadata.graph.registry.inventory.port_count +
                         page->metadata.graph.enabled_count;
    gridpico_result result = write_routing_header(write, context,
                                                  page->metadata.revision,
                                                  page->next_offset,
                                                  page->next_offset == total);
    for (size_t i = 0; result == GRIDPICO_OK && i < page->record_count; ++i) {
        const size_t record_index = offset + i;
        if (record_index < page->metadata.graph.registry.inventory.device_count) {
            result = write_routing_metadata_device(write, context, &page->metadata,
                                                   record_index);
        } else if (record_index < page->metadata.graph.registry.inventory.device_count +
                                 page->metadata.graph.registry.inventory.port_count) {
            result = write_routing_metadata_port(
                write, context, &page->metadata,
                record_index - page->metadata.graph.registry.inventory.device_count);
        } else {
            const size_t roster = page->metadata.graph.registry.inventory.device_count +
                                  page->metadata.graph.registry.inventory.port_count;
            const size_t page_route_start = offset > roster ? offset : roster;
            result = write_routing_route(write, context,
                                         &page->routes[record_index - page_route_start]);
        }
    }
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    human_reply_use_routing_metadata(write, context, NULL);
#endif
    return result;
}

static gridpico_result execute_routing_paged(gridpico_cli_frontend *frontend,
                                             bool continuation,
                                             gridpico_revision requested_revision,
                                             size_t offset,
                                             gridpico_cli_write_fn write,
                                             void *context)
{
    if (!routing_pages_bound(frontend)) return GRIDPICO_UNAVAILABLE;
    if ((continuation && requested_revision == 0) ||
        (!continuation && (requested_revision != 0 || offset != 0))) return GRIDPICO_INVALID;
    gridpico_patch_routing_page *page = frontend->routing_page_scratch;
    const gridpico_result result = frontend->routing_read_page(
        frontend->routing_context, requested_revision, offset, page);
    if (result != GRIDPICO_OK) return result;
    return write_routing_paged_page(page, requested_revision, offset, write, context);
}

static gridpico_result write_routing_route(gridpico_cli_write_fn write, void *context,
                                           const gridpico_local_enabled_route *route)
{
    const char *mode = local_mode_name(route->route.mode);
    const char *state = local_route_state_name(route->state);
    if (mode == NULL || state == NULL) return GRIDPICO_INVALID;
    char record[GRIDPICO_LOCAL_ROUTING_RECORD_BYTES + 1];
    const int size = snprintf(record, sizeof record, "ROUTE %u %u %s %s\r\n",
                              (unsigned)route->route.source,
                              (unsigned)route->route.destination, mode, state);
    if (size < 0 || (size_t)size > GRIDPICO_LOCAL_ROUTING_RECORD_BYTES)
        return GRIDPICO_CAPACITY;
    return write_bytes(write, context, record, (size_t)size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static gridpico_result write_routing_header(gridpico_cli_write_fn write, void *context,
                                            gridpico_revision revision, size_t next,
                                            bool at_end)
{
    char record[64];
    const int size = at_end
        ? snprintf(record, sizeof record, "ROUTING %llu -\r\n", (unsigned long long)revision)
        : snprintf(record, sizeof record, "ROUTING %llu %zu\r\n",
                   (unsigned long long)revision, next);
    if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
    return write_bytes(write, context, record, (size_t)size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static gridpico_result write_routing_page(const gridpico_local_routing_snapshot *snapshot,
                                          size_t offset, gridpico_cli_write_fn write,
                                          void *context)
{
    const gridpico_result validation = validate_local_routing_snapshot(snapshot);
    if (validation != GRIDPICO_OK) return validation;

    const gridpico_patch_inventory *inventory = &snapshot->graph.registry.inventory;
    const size_t total = inventory->device_count + inventory->port_count +
                         snapshot->graph.route_count;
    if (offset > total) return GRIDPICO_INVALID;

    const gridpico_local_enabled_route *routes[GRIDPICO_PATCH_MAX_BRANCHES];
    for (size_t i = 0; i < snapshot->graph.route_count; ++i) {
        routes[i] = &snapshot->graph.routes[i];
        if (!compatible_enabled_route(snapshot, &routes[i]->route)) return GRIDPICO_INVALID;
    }
    for (size_t i = 1; i < snapshot->graph.route_count; ++i) {
        const gridpico_local_enabled_route *route = routes[i];
        size_t j = i;
        while (j > 0 && compare_local_routes(route, routes[j - 1]) < 0) {
            routes[j] = routes[j - 1];
            --j;
        }
        routes[j] = route;
    }
    for (size_t i = 1; i < snapshot->graph.route_count; ++i) {
        if (compare_local_routes(routes[i - 1], routes[i]) == 0) return GRIDPICO_INVALID;
    }

    const size_t count = total - offset < GRIDPICO_LOCAL_ROUTING_PAGE_RECORDS
                             ? total - offset : GRIDPICO_LOCAL_ROUTING_PAGE_RECORDS;
    const size_t next = offset + count;
    gridpico_result result = write_routing_header(write, context, snapshot->revision,
                                                  next, next == total);
    if (result != GRIDPICO_OK) return result;
    for (size_t i = offset; i < next; ++i) {
        if (i < inventory->device_count) {
            result = write_routing_device(write, context, snapshot, i);
        } else if (i < inventory->device_count + inventory->port_count) {
            result = write_routing_port(write, context, snapshot,
                                        i - inventory->device_count);
        } else {
            result = write_routing_route(write, context,
                                         routes[i - inventory->device_count -
                                                inventory->port_count]);
        }
        if (result != GRIDPICO_OK) return result;
    }
    return GRIDPICO_OK;
}

static gridpico_result execute_routing_target(gridpico_cli_frontend *frontend,
                                              bool continuation,
                                              gridpico_revision requested_revision,
                                              size_t offset,
                                              gridpico_cli_write_fn write, void *context)
{
    if (frontend->routing_read == NULL || frontend->routing_scratch == NULL)
        return GRIDPICO_UNAVAILABLE;
    gridpico_local_routing_snapshot *snapshot = frontend->routing_scratch;
    const gridpico_result read_result = frontend->routing_read(frontend->routing_context,
                                                               snapshot);
    if (read_result != GRIDPICO_OK) return read_result;
    if (continuation && snapshot->revision != requested_revision) return GRIDPICO_UNAVAILABLE;
    if (offset > GRIDPICO_PATCH_MAX_DEVICES + GRIDPICO_PATCH_MAX_PORTS +
                     GRIDPICO_PATCH_MAX_BRANCHES) return GRIDPICO_INVALID;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    human_reply_use_routing_snapshot(write, context, snapshot);
#endif
    return write_routing_page(snapshot, offset, write, context);
}

static gridpico_result execute_routing_legacy(gridpico_cli_frontend *frontend,
                                              bool continuation,
                                              gridpico_revision requested_revision,
                                              size_t offset,
                                              gridpico_cli_write_fn write, void *context)
{
    if (frontend->read_local_routing == NULL) return GRIDPICO_UNAVAILABLE;
    gridpico_local_routing_snapshot snapshot = {0};
    const gridpico_result read_result = frontend->read_local_routing(
        frontend->session_context, &snapshot);
    if (read_result != GRIDPICO_OK) return read_result;
    if (continuation && snapshot.revision != requested_revision) return GRIDPICO_UNAVAILABLE;
    if (offset > GRIDPICO_PATCH_MAX_DEVICES + GRIDPICO_PATCH_MAX_PORTS +
                     GRIDPICO_PATCH_MAX_BRANCHES) return GRIDPICO_INVALID;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    human_reply_use_routing_snapshot(write, context, &snapshot);
    const gridpico_result page_result = write_routing_page(&snapshot, offset, write, context);
    human_reply_use_routing_snapshot(write, context, NULL);
    return page_result;
#else
    return write_routing_page(&snapshot, offset, write, context);
#endif
}

static gridpico_result execute_routing(gridpico_cli_frontend *frontend, const char *line,
                                       gridpico_cli_write_fn write, void *context)
{
    bool continuation;
    gridpico_revision requested_revision;
    size_t offset;
    if (!parse_routing_command(line, &continuation, &requested_revision, &offset))
        return GRIDPICO_INVALID;
    if (routing_pages_opted(frontend))
        return execute_routing_paged(frontend, continuation, requested_revision, offset,
                                      write, context);
    if (frontend->routing_read != NULL)
        return execute_routing_target(frontend, continuation, requested_revision, offset,
                                      write, context);
    return execute_routing_legacy(frontend, continuation, requested_revision, offset,
                                  write, context);
}

static const char *auto_skip_reason_name(gridpico_auto_route_skip_reason reason)
{
    switch (reason) {
    case GRIDPICO_AUTO_SKIP_USER_OFF: return "user-off";
    case GRIDPICO_AUTO_SKIP_COMPUTER_RETURN: return "computer-return";
    case GRIDPICO_AUTO_SKIP_SAME_PARENT: return "same-parent";
    case GRIDPICO_AUTO_SKIP_KNOWN_FEEDBACK: return "known-feedback";
    case GRIDPICO_AUTO_SKIP_CYCLE: return "cycle";
    case GRIDPICO_AUTO_SKIP_AUDITION_RESERVED: return "audition-reserved";
    case GRIDPICO_AUTO_SKIP_BRANCH_LIMIT: return "branch-limit";
    case GRIDPICO_AUTO_SKIP_FANOUT_LIMIT: return "fanout-limit";
    case GRIDPICO_AUTO_SKIP_UNAVAILABLE: return "unavailable";
    }
    return NULL;
}

static gridpico_result execute_auto_route_summary(gridpico_cli_frontend *frontend,
                                                  gridpico_cli_write_fn write,
                                                  void *context)
{
    if (frontend->read_auto_route_summary == NULL) return GRIDPICO_UNAVAILABLE;
    gridpico_auto_route_summary summary = {0};
    const gridpico_result result = frontend->read_auto_route_summary(
        frontend->auto_route_summary_context, &summary);
    if (result != GRIDPICO_OK) return result;

    const uint32_t classified = (uint32_t)summary.active + summary.pending +
                                summary.user_off + summary.feedback + summary.limit +
                                summary.unavailable;
    if (summary.revision == 0 ||
        summary.candidates > GRIDPICO_AUTO_ROUTE_MAX_PAIRS ||
        classified != summary.candidates) return GRIDPICO_INVALID;
    char record[GRIDPICO_CLI_RECORD_BYTES];
    const int size = snprintf(record, sizeof record,
                              "AUTO %llu %u %u %u %u %u %u %u",
                              (unsigned long long)summary.revision,
                              (unsigned)summary.candidates,
                              (unsigned)summary.active,
                              (unsigned)summary.pending,
                              (unsigned)summary.user_off,
                              (unsigned)summary.feedback,
                              (unsigned)summary.limit,
                              (unsigned)summary.unavailable);
    if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
    return write_record(write, context, record, (size_t)size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static bool parse_auto_route_explain_command(
    const char *line, gridpico_revision *expected_revision, uint16_t *offset)
{
    if (line == NULL || expected_revision == NULL || offset == NULL) return false;
    if (strcmp(line, "autoroute explain") == 0) {
        *expected_revision = 0;
        *offset = 0;
        return true;
    }
    const size_t length = strlen(line);
    if (length == 0 || length >= GRIDPICO_CLI_LINE_BYTES) return false;
    char buffer[GRIDPICO_CLI_LINE_BYTES];
    memcpy(buffer, line, length + 1);
    char *tokens[4];
    size_t count = 0;
    char *cursor = buffer;
    while (*cursor != '\0') {
        if (*cursor == ' ' || count == sizeof tokens / sizeof tokens[0]) return false;
        tokens[count++] = cursor;
        char *space = strchr(cursor, ' ');
        if (space == NULL) break;
        *space = '\0';
        cursor = space + 1;
        if (*cursor == '\0' || *cursor == ' ') return false;
    }
    uint64_t revision;
    uint64_t parsed_offset;
    if (count != 4 || strcmp(tokens[0], "autoroute") != 0 ||
        strcmp(tokens[1], "explain") != 0 ||
        !parse_unsigned_decimal(tokens[2], strlen(tokens[2]), &revision) ||
        revision == 0 ||
        !parse_unsigned_decimal(tokens[3], strlen(tokens[3]), &parsed_offset) ||
        parsed_offset > UINT16_MAX) return false;
    *expected_revision = (gridpico_revision)revision;
    *offset = (uint16_t)parsed_offset;
    return true;
}

static gridpico_result validate_auto_route_explain_page(
    const gridpico_auto_route_explain_page *page,
    gridpico_revision expected_revision, uint16_t offset)
{
    if (page->revision == 0 || page->routing_revision == 0) return GRIDPICO_INVALID;
    if (expected_revision != 0 && page->revision != expected_revision)
        return GRIDPICO_UNAVAILABLE;
    if (page->total_count > GRIDPICO_AUTO_ROUTE_MAX_PAIRS ||
        offset > page->total_count) return GRIDPICO_INVALID;
    const uint16_t remaining = (uint16_t)(page->total_count - offset);
    const uint8_t expected_records = (uint8_t)(remaining < GRIDPICO_LOCAL_ROUTING_PAGE_RECORDS
                                                   ? remaining
                                                   : GRIDPICO_LOCAL_ROUTING_PAGE_RECORDS);
    if (page->record_count != expected_records ||
        page->next_offset != (uint16_t)(offset + expected_records)) return GRIDPICO_INVALID;
    for (size_t i = 0; i < page->record_count; ++i) {
        const gridpico_auto_route_skip *record = &page->records[i];
        if (record->source == 0 || record->destination == 0 ||
            auto_skip_reason_name(record->reason) == NULL) return GRIDPICO_INVALID;
        if (i > 0) {
            const gridpico_auto_route_skip *previous = &page->records[i - 1];
            if (record->source < previous->source ||
                (record->source == previous->source &&
                 record->destination <= previous->destination)) return GRIDPICO_INVALID;
        }
    }
    return GRIDPICO_OK;
}

static gridpico_result execute_auto_route_explain(gridpico_cli_frontend *frontend,
                                                  const char *line,
                                                  gridpico_cli_write_fn write,
                                                  void *context)
{
    gridpico_revision expected_revision;
    uint16_t offset;
    if (!parse_auto_route_explain_command(line, &expected_revision, &offset))
        return GRIDPICO_INVALID;
    if (frontend->read_auto_route_explain == NULL) return GRIDPICO_UNAVAILABLE;
    gridpico_auto_route_explain_page page = {0};
    const gridpico_result result = frontend->read_auto_route_explain(
        frontend->auto_route_explain_context, expected_revision, offset, &page);
    if (result != GRIDPICO_OK) return result;
    const gridpico_result valid = validate_auto_route_explain_page(
        &page, expected_revision, offset);
    if (valid != GRIDPICO_OK) return valid;

    char record[GRIDPICO_CLI_RECORD_BYTES];
    const bool final_page = page.next_offset == page.total_count;
    const int size = final_page
        ? snprintf(record, sizeof record, "AUTO_EXPLAIN %llu %llu %u -",
                   (unsigned long long)page.revision,
                   (unsigned long long)page.routing_revision,
                   (unsigned)page.total_count)
        : snprintf(record, sizeof record, "AUTO_EXPLAIN %llu %llu %u %u",
                   (unsigned long long)page.revision,
                   (unsigned long long)page.routing_revision,
                   (unsigned)page.total_count, (unsigned)page.next_offset);
    if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
    if (!write_record(write, context, record, (size_t)size)) return GRIDPICO_UNAVAILABLE;
    for (size_t i = 0; i < page.record_count; ++i) {
        const gridpico_auto_route_skip *skip = &page.records[i];
        const int row_size = snprintf(record, sizeof record, "AUTO_SKIP %u %u %s",
                                      (unsigned)skip->source,
                                      (unsigned)skip->destination,
                                      auto_skip_reason_name(skip->reason));
        if (row_size < 0 || (size_t)row_size >= sizeof record) return GRIDPICO_CAPACITY;
        if (!write_record(write, context, record, (size_t)row_size))
            return GRIDPICO_UNAVAILABLE;
    }
    return GRIDPICO_OK;
}

static const char *error_record(gridpico_result result)
{
    switch (result) {
    case GRIDPICO_INVALID:
        return "ERR INVALID";
    case GRIDPICO_CAPACITY:
        return "ERR CAPACITY";
    case GRIDPICO_UNAVAILABLE:
        return "ERR UNAVAILABLE";
    case GRIDPICO_OK:
        break;
    }
    return "ERR INVALID";
}

typedef struct {
    bool read_only;
    bool running;
    gridpico_revision expected_revision;
} forwarding_command;

static bool parse_forwarding_command(const char *line, forwarding_command *command)
{
    if (line == NULL || command == NULL) return false;
    if (strcmp(line, "forwarding") == 0) {
        *command = (forwarding_command){.read_only = true};
        return true;
    }
    const size_t length = strlen(line);
    if (length == 0 || length >= GRIDPICO_CLI_LINE_BYTES) return false;
    char buffer[GRIDPICO_CLI_LINE_BYTES];
    memcpy(buffer, line, length + 1);
    char *tokens[4];
    size_t count = 0;
    char *cursor = buffer;
    while (*cursor != '\0') {
        if (*cursor == ' ' || count == sizeof tokens / sizeof tokens[0]) return false;
        tokens[count++] = cursor;
        char *space = strchr(cursor, ' ');
        if (space == NULL) break;
        *space = '\0';
        cursor = space + 1;
        if (*cursor == '\0' || *cursor == ' ') return false;
    }
    uint64_t revision;
    if (count != 4 || strcmp(tokens[0], "forwarding") != 0 ||
        strcmp(tokens[2], "if") != 0 ||
        !parse_unsigned_decimal(tokens[3], strlen(tokens[3]), &revision) ||
        revision == 0) return false;
    bool running;
    if (strcmp(tokens[1], "running") == 0) running = true;
    else if (strcmp(tokens[1], "paused") == 0) running = false;
    else return false;
    *command = (forwarding_command){
        .read_only = false,
        .running = running,
        .expected_revision = (gridpico_revision)revision,
    };
    return true;
}

static gridpico_result write_forwarding_status(
    gridpico_cli_write_fn write, void *context,
    const gridpico_forwarding_status *status)
{
    if (status == NULL || status->revision == 0) return GRIDPICO_INVALID;
    char record[GRIDPICO_CLI_RECORD_BYTES];
    const int size = snprintf(record, sizeof record, "FORWARDING %s %llu",
                              status->running ? "RUNNING" : "PAUSED",
                              (unsigned long long)status->revision);
    if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
    return write_record(write, context, record, (size_t)size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static gridpico_result execute_forwarding(gridpico_cli_frontend *frontend,
                                          const char *line,
                                          gridpico_cli_write_fn write,
                                          void *context)
{
    forwarding_command command = {0};
    if (!parse_forwarding_command(line, &command)) return GRIDPICO_INVALID;
    gridpico_forwarding_status status = {0};
    gridpico_result result;
    if (command.read_only) {
        if (frontend->read_forwarding == NULL) return GRIDPICO_UNAVAILABLE;
        result = frontend->read_forwarding(frontend->musical_control_context, &status);
    } else {
        if (frontend->read_forwarding == NULL || frontend->apply_forwarding == NULL)
            return GRIDPICO_UNAVAILABLE;
        result = frontend->apply_forwarding(frontend->musical_control_context,
                                            command.running,
                                            command.expected_revision, &status);
    }
    return result == GRIDPICO_OK ? write_forwarding_status(write, context, &status)
                                 : result;
}

enum {
    CLI_PANIC_RESPONSE_BYTES =
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE && \
    defined(PICO_RP2040) && PICO_RP2040 && \
    defined(GRIDPICO_RP2040_MATRIX_CLI) && \
    defined(GRIDPICO_RP2040_PICO7_NORMAL) && \
    !defined(GRIDPICO_RP2040_PROGRAM_CHANGE_BENCH)
        45 * GRIDPICO_PATCH_MAX_PORTS + 36,
#else
        1692,
#endif
    CLI_PANIC_RESPONSE_RECORDS = 38
};

_Static_assert(GRIDPICO_PATCH_MAX_PORTS <= 36,
               "M1a Panic transcript bound assumes at most 36 outputs");
_Static_assert(GRIDPICO_PATCH_MAX_PORTS * 45 + 36 <= CLI_PANIC_RESPONSE_BYTES,
               "M1a Panic transcript must fit before admission");
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE && \
    defined(PICO_RP2040) && PICO_RP2040 && \
    defined(GRIDPICO_RP2040_MATRIX_CLI) && \
    defined(GRIDPICO_RP2040_PICO7_NORMAL) && \
    !defined(GRIDPICO_RP2040_PROGRAM_CHANGE_BENCH)
_Static_assert(CLI_PANIC_RESPONSE_BYTES == 891,
               "Normal Pico7 Panic response staging is fixed at 891 bytes");
#else
_Static_assert(CLI_PANIC_RESPONSE_BYTES == 1692,
               "Other profiles retain their Panic response staging");
#endif
_Static_assert(GRIDPICO_PATCH_MAX_PORTS + 2 <= CLI_PANIC_RESPONSE_RECORDS,
               "M1a Panic transcript record bound is too small");

typedef struct {
    char bytes[CLI_PANIC_RESPONSE_BYTES];
    size_t size;
    size_t records;
} panic_response;

static const char *panic_stage_state_name(gridpico_panic_stage_state state)
{
    switch (state) {
    case GRIDPICO_PANIC_STAGE_NONE: return "NONE";
    case GRIDPICO_PANIC_STAGE_RUNNING: return "RUNNING";
    case GRIDPICO_PANIC_STAGE_COMPLETE: return "COMPLETE";
    case GRIDPICO_PANIC_STAGE_CANCELLED: return "CANCELLED";
    }
    return NULL;
}

static const char *panic_output_state_name(gridpico_panic_output_state state)
{
    switch (state) {
    case GRIDPICO_PANIC_OUTPUT_PENDING: return "PENDING";
    case GRIDPICO_PANIC_OUTPUT_COMPLETE: return "COMPLETE";
    case GRIDPICO_PANIC_OUTPUT_REFUSED: return "REFUSED";
    case GRIDPICO_PANIC_OUTPUT_CANCELLED: return "CANCELLED";
    case GRIDPICO_PANIC_OUTPUT_UNCONFIRMED: return "UNCONFIRMED";
    }
    return NULL;
}

static bool panic_stage_valid_limit(const gridpico_panic_stage_report *report,
                                   uint16_t max_requested)
{
    if (report == NULL || panic_stage_state_name(report->state) == NULL ||
        report->count > GRIDPICO_PATCH_MAX_PORTS ||
        (report->state == GRIDPICO_PANIC_STAGE_NONE && report->count != 0))
        return false;
    gridpico_port_id previous = 0;
    for (size_t i = 0; i < report->count; ++i) {
        const gridpico_panic_output *output = &report->outputs[i];
        if (output->output.endpoint == 0 || output->output.endpoint <= previous ||
            output->output.generation == 0 || output->requested_count == 0 ||
            output->requested_count > max_requested ||
            output->accepted_count > output->requested_count ||
            panic_output_state_name(output->state) == NULL) return false;
        if (output->state == GRIDPICO_PANIC_OUTPUT_COMPLETE &&
            output->accepted_count != output->requested_count) return false;
        if (output->state == GRIDPICO_PANIC_OUTPUT_UNCONFIRMED &&
            output->accepted_count != 0) return false;
        if (report->state != GRIDPICO_PANIC_STAGE_RUNNING &&
            output->state == GRIDPICO_PANIC_OUTPUT_PENDING) return false;
        previous = output->output.endpoint;
    }
    return true;
}

static bool panic_stage_valid(const gridpico_panic_stage_report *report)
{
    return panic_stage_valid_limit(report, 16);
}

static bool panic_response_add(panic_response *response,
                               const char *record, size_t length)
{
    if (response == NULL || record == NULL ||
        response->records >= CLI_PANIC_RESPONSE_RECORDS ||
        length > sizeof response->bytes - response->size ||
        sizeof("\r\n") - 1 > sizeof response->bytes - response->size - length)
        return false;
    memcpy(response->bytes + response->size, record, length);
    response->size += length;
    memcpy(response->bytes + response->size, "\r\n", sizeof("\r\n") - 1);
    response->size += sizeof("\r\n") - 1;
    ++response->records;
    return true;
}

static bool panic_response_format(panic_response *response, const char *format,
                                  unsigned port, unsigned generation,
                                  unsigned requested, unsigned accepted,
                                  const char *state)
{
    char record[GRIDPICO_CLI_RECORD_BYTES];
    int size;
    if (strcmp(format, "header") == 0) {
        size = snprintf(record, sizeof record, "PANIC_STAGE CC123 %s %u", state, port);
    } else {
        const char *accepted_text = strcmp(format, "unknown") == 0 ? "-" : NULL;
        size = accepted_text != NULL
            ? snprintf(record, sizeof record, "PANIC_OUT %u %u %u - %s",
                       port, generation, requested, state)
            : snprintf(record, sizeof record, "PANIC_OUT %u %u %u %u %s",
                       port, generation, requested, accepted, state);
    }
    return size >= 0 && (size_t)size < sizeof record &&
           panic_response_add(response, record, (size_t)size);
}

static gridpico_result read_or_start_panic(gridpico_cli_frontend *frontend,
                                           bool start,
                                           gridpico_cli_write_fn write,
                                           void *context)
{
    if (frontend->read_panic == NULL || frontend->panic_scratch == NULL ||
        (start && frontend->apply_panic == NULL)) return GRIDPICO_UNAVAILABLE;
    const gridpico_result result = start
        ? frontend->apply_panic(frontend->musical_control_context,
                                frontend->panic_scratch)
        : frontend->read_panic(frontend->musical_control_context,
                               frontend->panic_scratch);
    if (result != GRIDPICO_OK) return result;

    const gridpico_panic_stage_report *report = frontend->panic_scratch;
    if (!panic_stage_valid(report)) return GRIDPICO_INVALID;
    panic_response response = {0};
    if (!panic_response_format(&response, "header", (unsigned)report->count, 0, 0, 0,
                               panic_stage_state_name(report->state)))
        return GRIDPICO_CAPACITY;
    for (size_t i = 0; i < report->count; ++i) {
        const gridpico_panic_output *output = &report->outputs[i];
        const bool unknown = output->state == GRIDPICO_PANIC_OUTPUT_UNCONFIRMED;
        if (!panic_response_format(&response, unknown ? "unknown" : "row",
                                   (unsigned)output->output.endpoint,
                                   (unsigned)output->output.generation,
                                   (unsigned)output->requested_count,
                                   (unsigned)output->accepted_count,
                                   panic_output_state_name(output->state)))
            return GRIDPICO_CAPACITY;
    }
    if (!panic_response_add(&response, "OK", sizeof("OK") - 1))
        return GRIDPICO_CAPACITY;
    return write_bytes(write, context, response.bytes, response.size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
static gridpico_result execute_panic_sweep(gridpico_cli_frontend *frontend,
                                           const char *line,
                                           gridpico_cli_write_fn write,
                                           void *context,
                                           bool *response_emitted);
#endif

static gridpico_result execute_panic(gridpico_cli_frontend *frontend,
                                     const char *line,
                                     gridpico_cli_write_fn write,
                                     void *context,
                                     bool *response_emitted)
{
    if (response_emitted == NULL) return GRIDPICO_INVALID;
    *response_emitted = false;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    if (strncmp(line, "panic sweep", sizeof("panic sweep") - 1) == 0 &&
        (line[sizeof("panic sweep") - 1] == '\0' ||
         line[sizeof("panic sweep") - 1] == ' '))
        return execute_panic_sweep(frontend, line, write, context,
                                   response_emitted);
#endif
    if (strcmp(line, "panic") == 0) {
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE && \
    defined(PICO_RP2040) && PICO_RP2040 && \
    defined(GRIDPICO_RP2040_MATRIX_CLI) && \
    defined(GRIDPICO_RP2040_PICO7_NORMAL) && \
    !defined(GRIDPICO_RP2040_PROGRAM_CHANGE_BENCH)
        /* Keep the selected target's start reply out of the report formatter. */
        {
            const bool human_reply = write == human_reply_write && context != NULL;
            if (frontend->read_panic == NULL || frontend->apply_panic == NULL ||
                frontend->panic_scratch == NULL) {
                if (human_reply) {
                    const char *reply = error_record(GRIDPICO_UNAVAILABLE);
                    const human_reply_writer *human = context;
                    (void)write_record(human->write, human->context, reply, strlen(reply));
                    *response_emitted = true;
                }
                return GRIDPICO_UNAVAILABLE;
            }
            const gridpico_result result = frontend->apply_panic(
                frontend->musical_control_context, frontend->panic_scratch);
            if (human_reply) {
                const human_reply_writer *human = context;
                const char *reply = result == GRIDPICO_OK ? "OK" : error_record(result);
                (void)write_record(human->write, human->context, reply, strlen(reply));
                *response_emitted = true;
            }
            return result;
        }
#else
        /* Keep the no-provider path out of the staged-reply frame. */
        if (frontend->read_panic == NULL || frontend->apply_panic == NULL ||
            frontend->panic_scratch == NULL) return GRIDPICO_UNAVAILABLE;
        const gridpico_result result =
            read_or_start_panic(frontend, true, write, context);
        *response_emitted = result == GRIDPICO_OK;
        return result;
#endif
    }
    if (strcmp(line, "panic status") == 0) {
        /* Status only needs the reader and its caller-owned report. */
        if (frontend->read_panic == NULL || frontend->panic_scratch == NULL)
            return GRIDPICO_UNAVAILABLE;
        const gridpico_result result =
            read_or_start_panic(frontend, false, write, context);
        *response_emitted = result == GRIDPICO_OK;
        return result;
    }
    return GRIDPICO_INVALID;
}

#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
enum {
    CLI_PANIC_M1B_MACHINE_BYTES = 3728,
    CLI_PANIC_M1B_RECORDS = 76,
    CLI_PANIC_M1B_REPLY_BYTES = 8192,
    CLI_PANIC_M1B_HUMAN_EXTRA_PER_RECORD = 26
};

_Static_assert(GRIDPICO_PATCH_MAX_PORTS <= 36,
               "M1b Panic transcript bound assumes at most 36 outputs");
_Static_assert(CLI_PANIC_M1B_MACHINE_BYTES +
                   CLI_PANIC_M1B_RECORDS * CLI_PANIC_M1B_HUMAN_EXTRA_PER_RECORD <=
                   CLI_PANIC_M1B_REPLY_BYTES,
               "M1b Human transcript must fit the bounded 8 KiB reply");
_Static_assert(GRIDPICO_PATCH_MAX_PORTS * 2 + 4 <= CLI_PANIC_M1B_RECORDS,
               "M1b Panic transcript record bound is too small");

typedef struct {
    char bytes[CLI_PANIC_M1B_MACHINE_BYTES];
    size_t size;
    size_t records;
} panic_m1b_reply;

typedef struct {
    char bytes[CLI_PANIC_M1B_REPLY_BYTES];
    size_t size;
    bool overflow;
} panic_m1b_human_capture;

static const char *panic_window_name(gridpico_panic_window window)
{
    switch (window) {
    case GRIDPICO_PANIC_IDLE: return "IDLE";
    case GRIDPICO_PANIC_WAIT: return "WAIT";
    case GRIDPICO_PANIC_OPEN: return "OPEN";
    case GRIDPICO_PANIC_CLOSED: return "CLOSED";
    }
    return NULL;
}

static bool panic_sweep_stage_valid(const gridpico_panic_stage_report *report)
{
    if (!panic_stage_valid_limit(report, 2048)) return false;
    for (size_t i = 0; i < report->count; ++i) {
        const uint16_t requested = report->outputs[i].requested_count;
        if (requested < 128 || requested > 2048 || requested % 128 != 0)
            return false;
    }
    return true;
}

static bool panic_sweep_status_valid(const gridpico_panic_sweep_status *status)
{
    if (status == NULL || panic_window_name(status->window) == NULL ||
        !panic_stage_valid(&status->cc123) ||
        !panic_sweep_stage_valid(&status->sweep)) return false;

    switch (status->window) {
    case GRIDPICO_PANIC_IDLE:
        return status->cycle == 0 && status->wait_us == 0 &&
               status->remaining_us == 0 &&
               status->cc123.state == GRIDPICO_PANIC_STAGE_NONE &&
               status->sweep.state == GRIDPICO_PANIC_STAGE_NONE;
    case GRIDPICO_PANIC_WAIT:
        return status->cycle != 0 && status->wait_us != 0 &&
               status->wait_us <= 1000001u &&
               status->remaining_us > status->wait_us &&
               status->remaining_us <= 10000000u &&
               status->sweep.state == GRIDPICO_PANIC_STAGE_NONE;
    case GRIDPICO_PANIC_OPEN:
        return status->cycle != 0 && status->wait_us == 0 &&
               status->remaining_us != 0 && status->remaining_us < 9000000u &&
               status->cc123.state != GRIDPICO_PANIC_STAGE_NONE &&
               status->sweep.state == GRIDPICO_PANIC_STAGE_NONE;
    case GRIDPICO_PANIC_CLOSED:
        return status->cycle != 0 && status->wait_us == 0 &&
               status->remaining_us <= 10000000u;
    }
    return false;
}

static bool panic_m1b_add(panic_m1b_reply *reply,
                          const char *record, size_t length)
{
    if (reply == NULL || record == NULL ||
        reply->records >= CLI_PANIC_M1B_RECORDS ||
        reply->size > CLI_PANIC_M1B_MACHINE_BYTES ||
        length > CLI_PANIC_M1B_MACHINE_BYTES - reply->size ||
        2 > CLI_PANIC_M1B_MACHINE_BYTES - reply->size - length) return false;
    memcpy(reply->bytes + reply->size, record, length);
    reply->size += length;
    memcpy(reply->bytes + reply->size, "\r\n", 2);
    reply->size += 2;
    ++reply->records;
    return true;
}

static bool panic_m1b_format(panic_m1b_reply *reply,
                             unsigned port, unsigned generation,
                             unsigned requested, unsigned accepted,
                             const char *state)
{
    char record[GRIDPICO_CLI_RECORD_BYTES];
    int length;
    if (accepted == UINT_MAX) {
        length = snprintf(record, sizeof record, "PANIC_OUT %u %u %u - %s",
                          port, generation, requested, state);
    } else {
        length = snprintf(record, sizeof record, "PANIC_OUT %u %u %u %u %s",
                          port, generation, requested, accepted, state);
    }
    return length >= 0 && (size_t)length < sizeof record &&
           panic_m1b_add(reply, record, (size_t)length);
}

static bool panic_m1b_add_window(panic_m1b_reply *reply,
                                 const gridpico_panic_sweep_status *status)
{
    char record[GRIDPICO_CLI_RECORD_BYTES];
    int length;
    if (status->window == GRIDPICO_PANIC_IDLE) {
        length = snprintf(record, sizeof record, "PANIC_WINDOW 0 IDLE - -");
    } else if (status->window == GRIDPICO_PANIC_WAIT ||
               status->window == GRIDPICO_PANIC_OPEN) {
        length = snprintf(record, sizeof record, "PANIC_WINDOW %llu %s %u %u",
                          (unsigned long long)status->cycle,
                          panic_window_name(status->window), status->wait_us,
                          status->remaining_us);
    } else {
        length = snprintf(record, sizeof record, "PANIC_WINDOW %llu CLOSED - %u",
                          (unsigned long long)status->cycle,
                          status->remaining_us);
    }
    return length >= 0 && (size_t)length < sizeof record &&
           panic_m1b_add(reply, record, (size_t)length);
}

static bool panic_m1b_add_stage(panic_m1b_reply *reply, const char *name,
                                const gridpico_panic_stage_report *stage)
{
    char record[GRIDPICO_CLI_RECORD_BYTES];
    const int length = snprintf(record, sizeof record, "PANIC_STAGE %s %s %u",
                                name, panic_stage_state_name(stage->state),
                                (unsigned)stage->count);
    if (length < 0 || (size_t)length >= sizeof record ||
        !panic_m1b_add(reply, record, (size_t)length)) return false;
    for (size_t i = 0; i < stage->count; ++i) {
        const gridpico_panic_output *output = &stage->outputs[i];
        const bool unknown = output->state == GRIDPICO_PANIC_OUTPUT_UNCONFIRMED;
        if (!panic_m1b_format(reply, (unsigned)output->output.endpoint,
                              (unsigned)output->output.generation,
                              (unsigned)output->requested_count,
                              unknown ? UINT_MAX : (unsigned)output->accepted_count,
                              panic_output_state_name(output->state))) return false;
    }
    return true;
}

static void panic_m1b_capture_write(void *context, const char *bytes, size_t size)
{
    panic_m1b_human_capture *capture = context;
    if (capture == NULL || capture->overflow) return;
    if (capture->size > sizeof capture->bytes ||
        size > sizeof capture->bytes - capture->size) {
        capture->overflow = true;
        return;
    }
    memcpy(capture->bytes + capture->size, bytes, size);
    capture->size += size;
}

static gridpico_result emit_panic_sweep_status(
    gridpico_cli_frontend *frontend, gridpico_cli_write_fn write, void *context)
{
    const gridpico_panic_sweep_status *status = frontend->panic_sweep_scratch;
    if (!panic_sweep_status_valid(status)) return GRIDPICO_INVALID;
    panic_m1b_reply reply = {0};
    if (!panic_m1b_add_window(&reply, status) ||
        !panic_m1b_add_stage(&reply, "CC123", &status->cc123) ||
        !panic_m1b_add_stage(&reply, "SWEEP", &status->sweep) ||
        !panic_m1b_add(&reply, "OK", 2)) return GRIDPICO_CAPACITY;

    if (frontend->machine_format)
        return write_bytes(write, context, reply.bytes, reply.size)
                   ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;

    panic_m1b_human_capture human_capture = {0};
    human_reply_writer human = {
        .frontend = frontend,
        .write = panic_m1b_capture_write,
        .context = &human_capture,
    };
    human_reply_write(&human, reply.bytes, reply.size);
    if (human.overflow || human_capture.overflow) return GRIDPICO_CAPACITY;
    return write_bytes(write, context, human_capture.bytes, human_capture.size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static bool panic_sweep_bound(const gridpico_cli_frontend *frontend)
{
    return frontend->read_panic != NULL && frontend->apply_panic != NULL &&
           frontend->panic_scratch != NULL &&
           frontend->read_panic_sweep != NULL &&
           frontend->apply_panic_sweep != NULL &&
           frontend->panic_sweep_scratch != NULL;
}

static gridpico_result execute_panic_sweep(gridpico_cli_frontend *frontend,
                                           const char *line,
                                           gridpico_cli_write_fn write,
                                           void *context,
                                           bool *response_emitted)
{
    *response_emitted = false;
    if (strcmp(line, "panic sweep status") == 0) {
        if (!panic_sweep_bound(frontend)) return GRIDPICO_UNAVAILABLE;
        const gridpico_result result = frontend->read_panic_sweep(
            frontend->musical_control_context, frontend->panic_sweep_scratch);
        if (result != GRIDPICO_OK) return result;
        const gridpico_result emitted =
            emit_panic_sweep_status(frontend, write, context);
        *response_emitted = emitted == GRIDPICO_OK;
        return emitted;
    }

    static const char prefix[] = "panic sweep if ";
    if (strncmp(line, prefix, sizeof prefix - 1) == 0) {
        uint64_t cycle = 0;
        const char *guard = line + sizeof prefix - 1;
        if (!parse_unsigned_decimal(guard, strlen(guard), &cycle) || cycle == 0)
            return GRIDPICO_INVALID;
        if (!panic_sweep_bound(frontend)) return GRIDPICO_UNAVAILABLE;
        const gridpico_result result = frontend->apply_panic_sweep(
            frontend->musical_control_context, cycle,
            frontend->panic_sweep_scratch);
        if (result != GRIDPICO_OK) return result;
        const gridpico_panic_sweep_status *status = frontend->panic_sweep_scratch;
        if (!panic_sweep_status_valid(status) || status->cycle != cycle ||
            status->window != GRIDPICO_PANIC_CLOSED ||
            status->cc123.state == GRIDPICO_PANIC_STAGE_NONE ||
            status->cc123.state == GRIDPICO_PANIC_STAGE_RUNNING ||
            status->sweep.state == GRIDPICO_PANIC_STAGE_NONE)
            return GRIDPICO_INVALID;
        const gridpico_result emitted =
            emit_panic_sweep_status(frontend, write, context);
        *response_emitted = emitted == GRIDPICO_OK;
        return emitted;
    }
    return GRIDPICO_INVALID;
}
#endif

static const char *apc_role_state_name(gridpico_apc_role_state state, bool led)
{
    switch (state) {
    case GRIDPICO_APC_ROLE_NONE: return "none";
    case GRIDPICO_APC_ROLE_BOUND: return led ? NULL : "bound";
    case GRIDPICO_APC_ROLE_RESERVED: return led ? "reserved" : NULL;
    case GRIDPICO_APC_ROLE_RETIRING: return led ? "retiring" : NULL;
    case GRIDPICO_APC_ROLE_UNRESOLVED: return "unresolved";
    }
    return NULL;
}

static bool valid_apc_roles_status(const gridpico_apc_roles_status *status)
{
    if (status == NULL || status->revision == 0 || status->surface != 1) return false;
    const char *panel_state = apc_role_state_name(status->panel_state, false);
    const char *led_state = apc_role_state_name(status->led_state, true);
    if (panel_state == NULL || led_state == NULL) return false;
    if ((status->panel_state == GRIDPICO_APC_ROLE_NONE) != (status->panel_input == 0))
        return false;
    if ((status->led_state == GRIDPICO_APC_ROLE_NONE) != (status->led_output == 0))
        return false;
    return true;
}

static gridpico_result write_apc_roles(gridpico_cli_write_fn write, void *context,
                                       const gridpico_apc_roles_status *status)
{
    if (!valid_apc_roles_status(status)) return GRIDPICO_INVALID;
    char record[GRIDPICO_CLI_RECORD_BYTES];
    const int size = snprintf(record, sizeof record, "APC %llu %u %u %u %s %s",
                              (unsigned long long)status->revision,
                              (unsigned)status->surface,
                              (unsigned)status->panel_input,
                              (unsigned)status->led_output,
                              apc_role_state_name(status->panel_state, false),
                              apc_role_state_name(status->led_state, true));
    if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
    return write_record(write, context, record, (size_t)size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static bool parse_apc_role_command(const char *line, gridpico_apc_role_request *request)
{
    if (line == NULL || request == NULL) return false;
    const size_t length = strlen(line);
    if (length == 0 || length >= GRIDPICO_CLI_LINE_BYTES) return false;
    char buffer[GRIDPICO_CLI_LINE_BYTES];
    memcpy(buffer, line, length + 1);
    char *tokens[7];
    size_t count = 0;
    char *cursor = buffer;
    while (*cursor != '\0') {
        if (*cursor == ' ' || count == sizeof tokens / sizeof tokens[0]) return false;
        tokens[count++] = cursor;
        char *space = strchr(cursor, ' ');
        if (space == NULL) break;
        *space = '\0';
        cursor = space + 1;
        if (*cursor == '\0' || *cursor == ' ') return false;
    }
    uint64_t surface;
    if (count < 3 || strcmp(tokens[0], "apc") != 0 ||
        !parse_unsigned_decimal(tokens[2], strlen(tokens[2]), &surface) ||
        surface != 1) return false;

    uint64_t port;
    uint64_t revision;
    if (strcmp(tokens[1], "panel") == 0) {
        if (count != 6 || strcmp(tokens[4], "if") != 0 ||
            !parse_unsigned_decimal(tokens[3], strlen(tokens[3]), &port) ||
            port > UINT16_MAX ||
            !parse_unsigned_decimal(tokens[5], strlen(tokens[5]), &revision) ||
            revision == 0) return false;
        request->action = GRIDPICO_APC_ROLE_SET_PANEL;
    } else if (strcmp(tokens[1], "led") == 0) {
        if (count != 7 || strcmp(tokens[5], "if") != 0 ||
            !parse_unsigned_decimal(tokens[3], strlen(tokens[3]), &port) ||
            port == 0 || port > UINT16_MAX ||
            !parse_unsigned_decimal(tokens[6], strlen(tokens[6]), &revision) ||
            revision == 0) return false;
        if (strcmp(tokens[4], "mark") == 0) request->action = GRIDPICO_APC_ROLE_MARK_LED;
        else if (strcmp(tokens[4], "unmark") == 0)
            request->action = GRIDPICO_APC_ROLE_UNMARK_LED;
        else return false;
    } else {
        return false;
    }
    request->surface = (gridpico_apc_surface_id)surface;
    request->port = (gridpico_port_id)port;
    request->expected_revision = (gridpico_revision)revision;
    return true;
}

static gridpico_result execute_apc_roles(gridpico_cli_frontend *frontend,
                                         const char *line,
                                         gridpico_cli_write_fn write, void *context)
{
    if (strcmp(line, "apc") == 0) {
        if (frontend->read_apc_roles == NULL) return GRIDPICO_UNAVAILABLE;
        gridpico_apc_roles_status status = {0};
        const gridpico_result result = frontend->read_apc_roles(
            frontend->apc_roles_context, &status);
        return result == GRIDPICO_OK ? write_apc_roles(write, context, &status) : result;
    }

    gridpico_apc_role_request request = {0};
    if (!parse_apc_role_command(line, &request)) return GRIDPICO_INVALID;
    if (frontend->read_apc_roles == NULL || frontend->apply_apc_role == NULL)
        return GRIDPICO_UNAVAILABLE;
    gridpico_apc_roles_status status = {0};
    const gridpico_result result = frontend->apply_apc_role(
        frontend->apc_roles_context, &request, &status);
    return result == GRIDPICO_OK ? write_apc_roles(write, context, &status) : result;
}

static bool parse_transform_semitones(const char *text, int8_t *out)
{
    if (text == NULL || out == NULL || *text == '\0') return false;
    bool negative = false;
    if (*text == '-') {
        negative = true;
        ++text;
        if (*text == '\0') return false;
    }
    uint16_t magnitude = 0;
    for (; *text != '\0'; ++text) {
        if (*text < '0' || *text > '9') return false;
        const uint16_t digit = (uint16_t)(*text - '0');
        if (magnitude > (127u - digit) / 10u) return false;
        magnitude = (uint16_t)(magnitude * 10u + digit);
    }
    *out = (int8_t)(negative ? -(int)magnitude : (int)magnitude);
    return true;
}

static bool parse_note_transform_command(
    const char *line, gridpico_managed_note_transform_request *request)
{
    if (line == NULL || request == NULL) return false;
    const size_t length = strlen(line);
    if (length == 0 || length >= GRIDPICO_CLI_LINE_BYTES) return false;
    char buffer[GRIDPICO_CLI_LINE_BYTES];
    memcpy(buffer, line, length + 1);
    char *tokens[7];
    size_t count = 0;
    char *cursor = buffer;
    while (*cursor != '\0') {
        if (*cursor == ' ' || count == sizeof tokens / sizeof tokens[0]) return false;
        tokens[count++] = cursor;
        char *space = strchr(cursor, ' ');
        if (space == NULL) break;
        *space = '\0';
        cursor = space + 1;
        if (*cursor == '\0' || *cursor == ' ') return false;
    }
    if (count != 7 || strcmp(tokens[0], "transform") != 0 ||
        strcmp(tokens[5], "if") != 0) return false;

    uint64_t source;
    uint64_t destination;
    uint64_t channel;
    uint64_t revision;
    int8_t semitones;
    if (!parse_unsigned_decimal(tokens[1], strlen(tokens[1]), &source) ||
        source == 0 || source > UINT16_MAX ||
        !parse_unsigned_decimal(tokens[2], strlen(tokens[2]), &destination) ||
        destination == 0 || destination > UINT16_MAX ||
        !parse_transform_semitones(tokens[3], &semitones) ||
        !parse_unsigned_decimal(tokens[4], strlen(tokens[4]), &channel) ||
        channel > 16 ||
        !parse_unsigned_decimal(tokens[6], strlen(tokens[6]), &revision) ||
        revision == 0) return false;

    request->source = (gridpico_port_id)source;
    request->destination = (gridpico_port_id)destination;
    request->transform.transpose_semitones = semitones;
    request->transform.output_channel = (uint8_t)channel;
    request->expected_revision = (gridpico_revision)revision;
    return true;
}

static gridpico_result write_note_transform_status(
    gridpico_cli_write_fn write, void *context,
    const gridpico_managed_note_transform_request *request,
    const gridpico_managed_note_transform_status *status)
{
    if (request == NULL || status == NULL || status->revision == 0 ||
        status->transform.transpose_semitones < -127 ||
        status->transform.output_channel > 16) return GRIDPICO_INVALID;
    char record[GRIDPICO_CLI_RECORD_BYTES];
    const int size = snprintf(record, sizeof record, "TRANSFORM %u %u %d %u %llu",
                              (unsigned)request->source,
                              (unsigned)request->destination,
                              (int)status->transform.transpose_semitones,
                              (unsigned)status->transform.output_channel,
                              (unsigned long long)status->revision);
    if (size < 0 || (size_t)size >= sizeof record) return GRIDPICO_CAPACITY;
    return write_record(write, context, record, (size_t)size)
               ? GRIDPICO_OK : GRIDPICO_UNAVAILABLE;
}

static gridpico_result execute_note_transform(gridpico_cli_frontend *frontend,
                                              const char *line,
                                              gridpico_cli_write_fn write,
                                              void *context)
{
    gridpico_managed_note_transform_request request = {0};
    if (!parse_note_transform_command(line, &request)) return GRIDPICO_INVALID;
    if (frontend->apply_note_transform == NULL) return GRIDPICO_UNAVAILABLE;
    gridpico_managed_note_transform_status status = {0};
    const gridpico_result result = frontend->apply_note_transform(
        frontend->note_transform_context, &request, &status);
    return result == GRIDPICO_OK
               ? write_note_transform_status(write, context, &request, &status)
               : result;
}

static void terminal_response(void *context, const char *bytes, size_t size);

static void terminal_application_command(EmbeddedCli *cli, char *args, void *context)
{
    gridpico_cli_frontend *frontend = cli->appContext;
    const cli_help_entry *entry = context;
    char line[GRIDPICO_CLI_LINE_BYTES];
    const size_t name_size = strlen(entry->name);
    const size_t args_size = args == NULL ? 0 : strlen(args);
    if (name_size + (args_size == 0 ? 0 : args_size + 1) >= sizeof line) {
        (void)write_record(terminal_response, cli, "ERR CAPACITY", sizeof("ERR CAPACITY") - 1);
        return;
    }
    memcpy(line, entry->name, name_size);
    size_t offset = name_size;
    if (args_size != 0) {
        line[offset++] = ' ';
        memcpy(line + offset, args, args_size);
        offset += args_size;
    }
    line[offset] = '\0';
    (void)gridpico_cli_execute_line(frontend, line, terminal_response, cli);
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    frontend->editor_prompt_pending = 2;
#endif
}

static bool register_help_bindings(gridpico_cli_frontend *frontend)
{
    const cli_help_entry *entries[CLI_HELP_ENTRY_CAPACITY];
    const size_t count = help_entries(frontend, entries, sizeof entries / sizeof entries[0]);
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(entries[i]->name, "help") == 0) continue;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
        if (strcmp(entries[i]->name, "format") == 0) continue;
#endif
        if (!embeddedCliAddBinding(frontend->terminal, (CliCommandBinding){
                .name = entries[i]->name,
                .help = entries[i]->detail,
                .tokenizeArgs = false,
                .context = (void *)entries[i],
                .binding = terminal_application_command,
            })) {
            return false;
        }
    }
    /* Keep embedded-cli's parser/editor, but route its built-in help command
     * through the same executor and metadata as Diagnostics. */
    EmbeddedCliImpl *implementation = (EmbeddedCliImpl *)frontend->terminal->_impl;
    for (uint16_t i = 0; i < implementation->bindingsCount; ++i) {
        CliCommandBinding *binding = &implementation->bindings[i];
        if (strcmp(binding->name, "help") == 0) {
            binding->help = help_self.detail;
            binding->tokenizeArgs = false;
            binding->context = (void *)&help_self;
            binding->binding = terminal_application_command;
            return true;
        }
    }
    return false;
}

gridpico_result gridpico_cli_execute_line(gridpico_cli_frontend *frontend,
                                         const char *line,
                                         gridpico_cli_write_fn write,
                                         void *write_context)
{
    if (frontend == NULL || frontend->read_snapshot == NULL || write == NULL || line == NULL) {
        return GRIDPICO_INVALID;
    }
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    if (strcmp(line, "format machine") == 0 || strcmp(line, "format human") == 0) {
        const bool machine = strcmp(line, "format machine") == 0;
        const char *acknowledgement = machine
            ? "FORMAT MACHINE\r\nOK\r\n"
            : "FORMAT HUMAN\r\nOK\r\n";
        if (!write_bytes(write, write_context, acknowledgement,
                         strlen(acknowledgement))) return GRIDPICO_UNAVAILABLE;
        frontend->machine_format = machine;
        frontend->editor_suppress_prompt = true;
        return GRIDPICO_OK;
    }
#endif

    human_reply_writer human = {
        .frontend = frontend,
        .write = write,
        .context = write_context,
    };
    size_t input_size = 0;
    while (input_size < GRIDPICO_CLI_LINE_BYTES && line[input_size] != '\0')
        ++input_size;
    const bool line_too_long = input_size == GRIDPICO_CLI_LINE_BYTES;
#if defined(GRIDPICO_RP2040_MATRIX_CLI)
    bool machine = false;
    char machine_line[GRIDPICO_CLI_LINE_BYTES];
    if (!line_too_long && input_size >= 3 && line[input_size - 3] == ' ' &&
        line[input_size - 2] == '-' && line[input_size - 1] == 'm') {
        const size_t base_size = input_size - 3;
        if (base_size != 0 && line[base_size - 1] != ' ') {
            memcpy(machine_line, line, base_size);
            machine_line[base_size] = '\0';
            line = machine_line;
            machine = true;
        }
    }
#else
    const bool machine = frontend->machine_format;
#endif
    gridpico_cli_write_fn command_write = machine ? write : human_reply_write;
    void *command_context = machine ? write_context : &human;
    bool asynchronous = false;
    bool response_emitted = false;
    bool inventory = false;
    gridpico_result result = line_too_long ? GRIDPICO_CAPACITY
                                           : parse_command(line, &inventory);
    if (result == GRIDPICO_OK && inventory) {
        result = write_inventory(frontend, command_write, command_context);
    } else if (result == GRIDPICO_INVALID) {
        const cli_help_entry *entry = command_for_line(line);
        if (entry == NULL) {
            result = GRIDPICO_INVALID;
        } else {
            switch (entry->command) {
            case CLI_COMMAND_HELP: {
                const char *topic = strcmp(line, "help") == 0 ? NULL : line + 5;
                if (topic != NULL && (*topic == '\0' ||
                    (strchr(topic, ' ') != NULL && strcmp(topic, "color get") != 0 &&
                     strcmp(topic, "color set") != 0))) {
                    result = GRIDPICO_INVALID;
                } else {
                    result = execute_help(frontend, topic, command_write, command_context);
                }
                break;
            }
            case CLI_COMMAND_INVENTORY:
                result = strcmp(line, "inventory") == 0
                             ? write_inventory(frontend, command_write, command_context)
                             : GRIDPICO_INVALID;
                break;
            case CLI_COMMAND_STATUS:
                result = strcmp(line, "status") == 0
                             ? execute_status(frontend, command_write, command_context)
                             : GRIDPICO_INVALID;
                break;
            case CLI_COMMAND_LOGS:
                result = strcmp(line, "logs") == 0
                             ? execute_logs(frontend, command_write, command_context)
                             : GRIDPICO_INVALID;
                break;
            case CLI_COMMAND_COLOR:
                result = strncmp(line, "color ", 6) == 0
                             ? execute_color(frontend, line, command_write, command_context)
                             : GRIDPICO_INVALID;
                break;
            case CLI_COMMAND_ROUTE:
                if (strncmp(line, "route ", 6) != 0) {
                    result = GRIDPICO_INVALID;
                } else if (strstr(line, " if ") != NULL) {
                    result = execute_guarded_route(frontend, line, command_write, command_context);
                } else {
                    result = execute_local_route(frontend, line, command_write, command_context);
                }
                break;
            case CLI_COMMAND_ROUTING:
                result = strcmp(line, "routing") == 0 || strncmp(line, "routing ", 8) == 0
                             ? execute_routing(frontend, line, command_write, command_context)
                             : GRIDPICO_INVALID;
                break;
            case CLI_COMMAND_APC:
                result = strcmp(line, "apc") == 0 || strncmp(line, "apc ", 4) == 0
                             ? execute_apc_roles(frontend, line, command_write, command_context)
                             : GRIDPICO_INVALID;
                break;
            case CLI_COMMAND_TRANSFORM:
                result = strncmp(line, "transform ", sizeof("transform ") - 1) == 0
                             ? execute_note_transform(frontend, line, command_write, command_context)
                             : GRIDPICO_INVALID;
                break;
            case CLI_COMMAND_AUTOROUTE:
                if (strcmp(line, "autoroute") == 0) {
                    result = execute_auto_route_summary(frontend, command_write, command_context);
                } else if (strcmp(line, "autoroute explain") == 0 ||
                           strncmp(line, "autoroute explain ",
                                   sizeof("autoroute explain ") - 1) == 0) {
                    result = execute_auto_route_explain(frontend, line, command_write, command_context);
                } else {
                    result = GRIDPICO_INVALID;
                }
                break;
            case CLI_COMMAND_FORWARDING:
                result = strncmp(line, "forwarding", sizeof("forwarding") - 1) == 0 &&
                         (line[sizeof("forwarding") - 1] == '\0' ||
                          line[sizeof("forwarding") - 1] == ' ')
                             ? execute_forwarding(frontend, line, command_write, command_context)
                             : GRIDPICO_INVALID;
                break;
            case CLI_COMMAND_PANIC:
                result = strncmp(line, "panic", sizeof("panic") - 1) == 0 &&
                         (line[sizeof("panic") - 1] == '\0' ||
                          line[sizeof("panic") - 1] == ' ')
                             ? execute_panic(frontend, line, command_write, command_context,
                                             &response_emitted)
                             : GRIDPICO_INVALID;
                break;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
            case CLI_COMMAND_FORMAT:
                result = GRIDPICO_INVALID;
                break;
#endif
            case CLI_COMMAND_TRACE:
            case CLI_COMMAND_HUBTRACE: {
                const unsigned capability = entry->command == CLI_COMMAND_TRACE
                                                ? GRIDPICO_CLI_PLATFORM_TRACE
                                                : GRIDPICO_CLI_PLATFORM_HUBTRACE;
                const bool exact_form = entry->command == CLI_COMMAND_TRACE
                    ? (strcmp(line, "trace") == 0 || strcmp(line, "TRACE") == 0)
                    : (strcmp(line, "hubtrace") == 0 || strcmp(line, "HUBTRACE") == 0);
                result = !exact_form ? GRIDPICO_INVALID :
                         frontend->start_platform == NULL ||
                                 (frontend->platform_capabilities & capability) == 0
                             ? GRIDPICO_UNAVAILABLE
                             : frontend->start_platform(frontend->platform_context, capability);
                asynchronous = result == GRIDPICO_OK;
                break;
            }
            case CLI_COMMAND_BOOTSEL:
                /* Recovery is recognized only by the platform raw-byte parser. */
                result = GRIDPICO_INVALID;
                break;
            }
        }
    }
    if (!asynchronous && !response_emitted) {
        if (machine) {
            (void)write_record(write, write_context,
                               result == GRIDPICO_OK ? "OK" : error_record(result),
                               strlen(result == GRIDPICO_OK ? "OK" : error_record(result)));
        } else if (!human.overflow) {
            const char *final_record = result == GRIDPICO_OK ? "OK" : error_record(result);
            human_reply_write(&human, final_record, strlen(final_record));
            human_reply_write(&human, "\r\n", 2);
        }
    }
    if (!machine && human.overflow) {
        (void)human_emit(write, write_context,
                         "Capacity limit: the bounded human-readable reply is too large.");
        return GRIDPICO_CAPACITY;
    }
    return result;
}

static void terminal_write_char(EmbeddedCli *cli, char c)
{
    gridpico_cli_frontend *frontend = cli->appContext;
#if defined(GRIDPICO_RP2040_MATRIX_CLI)
    if (frontend->terminal_write != NULL)
        frontend->terminal_write(frontend->terminal_write_context, &c, 1);
#else
    EmbeddedCliImpl *implementation = (EmbeddedCliImpl *)cli->_impl;
    const char *line = implementation->cmdBuffer;
    const size_t line_size = implementation->cmdSize;
    const bool exact_format =
        (line_size == sizeof("format machine") - 1 &&
         memcmp(line, "format machine", sizeof("format machine") - 1) == 0) ||
        (line_size == sizeof("format human") - 1 &&
         memcmp(line, "format human", sizeof("format human") - 1) == 0);

    if (frontend->editor_suppress_linebreak != 0) {
        --frontend->editor_suppress_linebreak;
        return;
    }
    if (frontend->machine_format) return;
    if (frontend->editor_prompt_pending != 0) {
        --frontend->editor_prompt_pending;
        if (!frontend->machine_format && !frontend->editor_suppress_prompt &&
            frontend->terminal_write != NULL)
            frontend->terminal_write(frontend->terminal_write_context, &c, 1);
        if (frontend->editor_prompt_pending == 0)
            frontend->editor_suppress_prompt = false;
        return;
    }

    if (c == '\r' || c == '\n') {
        if (exact_format) {
            frontend->editor_prefix_size = 0;
            frontend->editor_suppress_linebreak = 1;
            return;
        }
        if (frontend->editor_prefix_size != 0 && frontend->terminal_write != NULL) {
            frontend->terminal_write(frontend->terminal_write_context,
                                     frontend->editor_prefix,
                                     frontend->editor_prefix_size);
            frontend->editor_prefix_size = 0;
        }
    } else if (c >= 0x20 && c <= 0x7e) {
        const bool format_prefix =
            (line_size <= sizeof("format machine") - 1 &&
             memcmp(line, "format machine", line_size) == 0) ||
            (line_size <= sizeof("format human") - 1 &&
             memcmp(line, "format human", line_size) == 0);
        if (format_prefix && frontend->editor_prefix_size < sizeof frontend->editor_prefix) {
            frontend->editor_prefix[frontend->editor_prefix_size++] = c;
            return;
        }
        if (frontend->editor_prefix_size != 0 && frontend->terminal_write != NULL) {
            frontend->terminal_write(frontend->terminal_write_context,
                                     frontend->editor_prefix,
                                     frontend->editor_prefix_size);
            frontend->editor_prefix_size = 0;
        }
    } else if (frontend->editor_prefix_size != 0 && frontend->terminal_write != NULL) {
        frontend->terminal_write(frontend->terminal_write_context,
                                 frontend->editor_prefix,
                                 frontend->editor_prefix_size);
        frontend->editor_prefix_size = 0;
    }
    if (frontend->terminal_write != NULL)
        frontend->terminal_write(frontend->terminal_write_context, &c, 1);
#endif
}

static void terminal_response(void *context, const char *bytes, size_t size)
{
    EmbeddedCli *cli = context;
#if defined(GRIDPICO_RP2040_MATRIX_CLI)
    for (size_t i = 0; i < size; ++i) {
        terminal_write_char(cli, bytes[i]);
    }
#else
    gridpico_cli_frontend *frontend = cli->appContext;
    if (frontend->terminal_write != NULL)
        frontend->terminal_write(frontend->terminal_write_context, bytes, size);
#endif
}

static void terminal_command(EmbeddedCli *cli, CliCommand *command)
{
    gridpico_cli_frontend *frontend = cli->appContext;
    char line[GRIDPICO_CLI_LINE_BYTES];
    const size_t name_size = strlen(command->name);
    const size_t args_size = command->args == NULL ? 0 : strlen(command->args);
    if (name_size + (args_size == 0 ? 0 : args_size + 1) >= sizeof line) {
        (void)write_record(terminal_response, cli, "ERR CAPACITY", sizeof("ERR CAPACITY") - 1);
        return;
    }
    memcpy(line, command->name, name_size);
    size_t offset = name_size;
    if (args_size != 0) {
        line[offset++] = ' ';
        memcpy(line + offset, command->args, args_size);
        offset += args_size;
    }
    line[offset] = '\0';
    (void)gridpico_cli_execute_line(frontend, line, terminal_response, cli);
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    frontend->editor_prompt_pending = 2;
#endif
}

gridpico_result gridpico_cli_init(gridpico_cli_frontend *frontend,
                                 void *session_context,
                                 gridpico_patch_read_snapshot_fn read_snapshot,
                                 gridpico_patch_read_device_color_fn read_device_color,
                                 gridpico_patch_set_device_color_fn set_device_color,
                                 void *log_context,
                                 gridpico_read_diagnostic_log_fn read_logs,
                                 gridpico_cli_write_fn terminal_write,
                                 void *terminal_write_context)
{
    if (frontend == NULL || read_snapshot == NULL || terminal_write == NULL) {
        return GRIDPICO_INVALID;
    }
    memset(frontend, 0, sizeof *frontend);
    frontend->session_context = session_context;
    frontend->read_snapshot = read_snapshot;
    frontend->read_device_color = read_device_color;
    frontend->set_device_color = set_device_color;
    frontend->log_context = log_context;
    frontend->read_logs = read_logs;
    frontend->terminal_write = terminal_write;
    frontend->terminal_write_context = terminal_write_context;
#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
    frontend->editor_prompt_pending = 2;
#endif
    EmbeddedCliConfig config = *embeddedCliDefaultConfig();
    config.invitation = "> ";
    config.rxBufferSize = GRIDPICO_CLI_RX_BYTES;
    /* embedded-cli reserves two bytes in the command buffer. */
    config.cmdBufferSize = GRIDPICO_CLI_LINE_BYTES + 2;
    config.historyBufferSize = GRIDPICO_CLI_HISTORY_BYTES;
    config.maxBindingCount = 14;
    config.cliBuffer = frontend->library_storage;
    config.cliBufferSize = GRIDPICO_CLI_LIBRARY_BYTES;
    config.enableAutoComplete = false;
    if (embeddedCliRequiredSize(&config) > GRIDPICO_CLI_LIBRARY_BYTES) {
        return GRIDPICO_CAPACITY;
    }
    frontend->terminal = embeddedCliNew(&config);
    if (frontend->terminal == NULL) {
        return GRIDPICO_CAPACITY;
    }
    frontend->terminal->appContext = frontend;
    frontend->terminal->writeChar = terminal_write_char;
    frontend->terminal->onCommand = terminal_command;
    return GRIDPICO_OK;
}

void gridpico_cli_bind_platform(gridpico_cli_frontend *frontend,
                                unsigned capabilities,
                                gridpico_cli_start_platform_fn start,
                                void *context)
{
    if (frontend == NULL) return;
    const unsigned trace_capabilities = GRIDPICO_CLI_PLATFORM_TRACE |
                                        GRIDPICO_CLI_PLATFORM_HUBTRACE;
    if (start == NULL) capabilities &= ~trace_capabilities;
    frontend->platform_capabilities = capabilities;
    frontend->start_platform = start;
    frontend->platform_context = context;
}

void gridpico_cli_bind_apc_patch(gridpico_cli_frontend *frontend,
                                 gridpico_apc_patch_read_fn read_apc_patch,
                                 gridpico_apc_patch_snapshot *scratch)
{
    if (frontend == NULL) return;
    frontend->read_apc_patch = read_apc_patch;
    frontend->apc_patch_scratch = read_apc_patch == NULL ? NULL : scratch;
}

void gridpico_cli_bind_routing(gridpico_cli_frontend *frontend, void *context,
                              gridpico_local_read_routing_fn read_routing,
                              gridpico_local_read_route_fn read_route,
                              gridpico_local_set_route_fn set_route,
                              gridpico_local_routing_snapshot *scratch)
{
    if (frontend == NULL) return;
    frontend->routing_context = context;
    frontend->routing_read = read_routing;
    frontend->routing_read_route = read_route;
    frontend->routing_set_route = set_route;
    frontend->routing_scratch = read_routing == NULL ? NULL : scratch;
    frontend->routing_read_metadata = NULL;
    frontend->routing_read_page = NULL;
    frontend->routing_read_guarded_pair = NULL;
    frontend->routing_page_scratch = NULL;
}

void gridpico_cli_bind_routing_pages(
    gridpico_cli_frontend *frontend, void *context,
    gridpico_result (*read_metadata)(void *context,
                                     gridpico_patch_routing_metadata *out),
    gridpico_result (*read_page)(void *context,
                                 gridpico_revision expected_revision,
                                 size_t offset,
                                 gridpico_patch_routing_page *out),
    gridpico_result (*read_guarded_pair)(void *context,
                                         gridpico_revision expected_revision,
                                         const gridpico_local_route *route,
                                         gridpico_local_route_status *out),
    gridpico_local_read_route_fn read_route,
    gridpico_local_set_route_fn set_route,
    gridpico_patch_routing_page *scratch)
{
    if (frontend == NULL) return;
    frontend->routing_context = context;
    frontend->routing_read = NULL;
    frontend->routing_scratch = NULL;
    frontend->routing_read_metadata = read_metadata;
    frontend->routing_read_page = read_page;
    frontend->routing_read_guarded_pair = read_guarded_pair;
    frontend->routing_read_route = read_route;
    frontend->routing_set_route = set_route;
    frontend->routing_page_scratch =
        read_metadata != NULL || read_page != NULL || read_guarded_pair != NULL
            ? scratch : NULL;
}

void gridpico_cli_bind_apc_roles(gridpico_cli_frontend *frontend, void *context,
                                gridpico_apc_read_roles_fn read_roles,
                                gridpico_apc_apply_role_fn apply_role)
{
    if (frontend == NULL) return;
    frontend->apc_roles_context = context;
    frontend->read_apc_roles = read_roles;
    frontend->apply_apc_role = apply_role;
}

void gridpico_cli_bind_note_transform(
    gridpico_cli_frontend *frontend, void *context,
    gridpico_apply_managed_note_transform_fn apply)
{
    if (frontend == NULL) return;
    frontend->note_transform_context = context;
    frontend->apply_note_transform = apply;
}

void gridpico_cli_bind_auto_route_summary(
    gridpico_cli_frontend *frontend, void *context,
    gridpico_read_auto_route_summary_fn read_summary)
{
    if (frontend == NULL) return;
    frontend->auto_route_summary_context = context;
    frontend->read_auto_route_summary = read_summary;
}

void gridpico_cli_bind_auto_route_explain(
    gridpico_cli_frontend *frontend, void *context,
    gridpico_read_auto_route_explain_fn read_explain)
{
    if (frontend == NULL) return;
    frontend->auto_route_explain_context = context;
    frontend->read_auto_route_explain = read_explain;
}

void gridpico_cli_bind_musical_control(
    gridpico_cli_frontend *frontend, void *context,
    gridpico_read_forwarding_fn read_forwarding,
    gridpico_apply_forwarding_fn apply_forwarding,
    gridpico_read_panic_fn read_panic,
    gridpico_apply_panic_fn apply_panic,
    gridpico_panic_stage_report *panic_scratch)
{
    if (frontend == NULL) return;
    frontend->musical_control_context = context;
    frontend->read_forwarding = read_forwarding;
    frontend->apply_forwarding = apply_forwarding;
    frontend->read_panic = read_panic;
    frontend->apply_panic = apply_panic;
    frontend->panic_scratch = panic_scratch;
}

#if !defined(GRIDPICO_RP2040_MATRIX_CLI)
void gridpico_cli_bind_panic_sweep(
    gridpico_cli_frontend *frontend,
    gridpico_read_panic_sweep_fn read_sweep,
    gridpico_apply_panic_sweep_fn apply_sweep,
    gridpico_panic_sweep_status *sweep_scratch)
{
    if (frontend == NULL) return;
    frontend->read_panic_sweep = read_sweep;
    frontend->apply_panic_sweep = apply_sweep;
    frontend->panic_sweep_scratch = sweep_scratch;
}
#endif

void gridpico_cli_receive(gridpico_cli_frontend *frontend, const char *bytes, size_t size)
{
    if (frontend == NULL || frontend->terminal == NULL || (bytes == NULL && size != 0)) {
        return;
    }
    for (size_t i = 0; i < size; ++i) {
        embeddedCliReceiveChar(frontend->terminal, bytes[i]);
    }
}

void gridpico_cli_process(gridpico_cli_frontend *frontend)
{
    if (frontend != NULL && frontend->terminal != NULL) {
        if (!frontend->help_bindings_registered) {
            if (!register_help_bindings(frontend)) {
                (void)write_record(terminal_response, frontend->terminal,
                                   "ERR CAPACITY", sizeof("ERR CAPACITY") - 1);
                return;
            }
            frontend->help_bindings_registered = true;
        }
        embeddedCliProcess(frontend->terminal);
    }
}
