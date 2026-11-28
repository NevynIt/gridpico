#include "frontends/cli/cli_frontend.h"
#include "platform/rp2040/router/cdc_cli.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char bytes[8192];
    size_t size;
} capture;

typedef struct {
    size_t snapshot_reads;
    size_t panic_reads;
    size_t panic_applies;
    gridpico_result apply_result;
    gridpico_patch_snapshot snapshot;
    gridpico_local_routing_snapshot routing;
    gridpico_local_route_status route_status;
    size_t route_writes;
    gridpico_panic_stage_report panic;
} fixture;

static void capture_write(void *context, const char *bytes, size_t size)
{
    capture *out = context;
    assert(size <= sizeof out->bytes - out->size);
    memcpy(out->bytes + out->size, bytes, size);
    out->size += size;
    out->bytes[out->size] = '\0';
}

static void clear(capture *out)
{
    out->size = 0;
    out->bytes[0] = '\0';
}

static gridpico_result read_snapshot(void *context, gridpico_patch_snapshot *out)
{
    fixture *state = context;
    ++state->snapshot_reads;
    *out = state->snapshot;
    return GRIDPICO_OK;
}

static gridpico_result read_color(void *context, gridpico_device_id device,
                                  gridpico_device_color *out)
{
    (void)context;
    assert(device == 1);
    *out = (gridpico_device_color){.revision = 4, .is_set = false};
    return GRIDPICO_OK;
}

static gridpico_result read_routing(void *context,
                                    gridpico_local_routing_snapshot *out)
{
    fixture *state = context;
    *out = state->routing;
    return GRIDPICO_OK;
}

static gridpico_result read_route(void *context, const gridpico_local_route *route,
                                  gridpico_local_route_status *out)
{
    fixture *state = context;
    assert(route->source == 1 && route->destination == 2 &&
           route->mode == GRIDPICO_LOCAL_MANAGED);
    *out = state->route_status;
    return GRIDPICO_OK;
}

static gridpico_result set_route(void *context,
                                 const gridpico_local_route_request *request)
{
    fixture *state = context;
    assert(request->route.source == 1 && request->route.destination == 2 &&
           request->route.mode == GRIDPICO_LOCAL_MANAGED);
    ++state->route_writes;
    state->routing.revision = 12;
    state->route_status.revision = 12;
    state->route_status.state = request->enabled
        ? GRIDPICO_PATCH_ROUTE_ACTIVE : GRIDPICO_PATCH_ROUTE_OFF;
    if (!request->enabled) state->routing.graph.route_count = 0;
    return GRIDPICO_OK;
}

static gridpico_result read_panic(void *context, gridpico_panic_stage_report *out)
{
    fixture *state = context;
    ++state->panic_reads;
    *out = state->panic;
    return GRIDPICO_OK;
}

static gridpico_result apply_panic(void *context, gridpico_panic_stage_report *out)
{
    fixture *state = context;
    ++state->panic_applies;
    if (state->apply_result == GRIDPICO_OK) *out = state->panic;
    return state->apply_result;
}

static void run(gridpico_cli_frontend *cli, capture *out, const char *command,
                gridpico_result expected_result)
{
    clear(out);
    assert(gridpico_cli_execute_line(cli, command, capture_write, out) == expected_result);
}

static void cdc_run(gridpico_cli_frontend *cli, capture *out, const char *command)
{
    gridpico_cdc_cli cdc = {0};
    const char *bytes = NULL;
    gridpico_cdc_cli_reset(&cdc);
    for (size_t i = 0; command[i] != '\0'; ++i)
        gridpico_cdc_cli_feed(&cdc, cli, (uint8_t)command[i], false);
    gridpico_cdc_cli_feed(&cdc, cli, '\n', false);
    clear(out);
    const size_t size = gridpico_cdc_cli_offer(&cdc, &bytes);
    assert(size != 0);
    capture_write(out, bytes, size);
    gridpico_cdc_cli_sent(&cdc, size);
    assert(gridpico_cdc_cli_offer(&cdc, &bytes) == 0);
}

int main(void)
{
    fixture state = {0};
    capture out = {0};
    gridpico_cli_frontend cli = {0};
    state.snapshot.revision = 7;
    state.snapshot.inventory.device_count = 1;
    state.snapshot.inventory.port_count = 2;
    state.snapshot.inventory.devices[0] = (gridpico_patch_device){
        .id = 1, .name = "MicroFreak", .state = GRIDPICO_PATCH_CONNECTED};
    state.snapshot.inventory.ports[0] = (gridpico_patch_port){
        .id = 1, .device = 1, .name = "MIDI In", .direction = GRIDPICO_PATCH_INPUT,
        .state = GRIDPICO_PATCH_CONNECTED, .patch_eligible = true};
    state.snapshot.inventory.ports[1] = (gridpico_patch_port){
        .id = 2, .device = 1, .name = "MIDI Out", .direction = GRIDPICO_PATCH_OUTPUT,
        .state = GRIDPICO_PATCH_CONNECTED, .patch_eligible = true};
    state.routing.revision = 11;
    state.routing.graph.revision = 7;
    state.routing.graph.registry.inventory = state.snapshot.inventory;
    state.routing.graph.registry.port_capabilities[0] = GRIDPICO_LOCAL_PORT_MANAGED;
    state.routing.graph.registry.port_capabilities[1] = GRIDPICO_LOCAL_PORT_MANAGED;
    state.routing.availability[0] = GRIDPICO_LOCAL_FREE;
    state.routing.availability[1] = GRIDPICO_LOCAL_FREE;
    state.routing.graph.route_count = 1;
    state.routing.graph.routes[0] = (gridpico_local_enabled_route){
        .route = {.source = 1, .destination = 2, .mode = GRIDPICO_LOCAL_MANAGED},
        .state = GRIDPICO_PATCH_ROUTE_ACTIVE};
    state.route_status = (gridpico_local_route_status){
        .revision = 11, .state = GRIDPICO_PATCH_ROUTE_ACTIVE};
    state.panic.state = GRIDPICO_PANIC_STAGE_RUNNING;
    state.panic.count = 1;
    state.panic.outputs[0] = (gridpico_panic_output){
        .output = {.endpoint = 3, .generation = 9}, .requested_count = 16,
        .accepted_count = 7, .state = GRIDPICO_PANIC_OUTPUT_PENDING};
    state.apply_result = GRIDPICO_OK;

    cli.session_context = &state;
    cli.read_snapshot = read_snapshot;
    cli.read_device_color = read_color;
    gridpico_cli_bind_routing(&cli, &state, read_routing, read_route, set_route,
                              &state.routing);
    gridpico_cli_bind_musical_control(&cli, &state, NULL, NULL, read_panic,
                                      apply_panic, &state.panic);

    run(&cli, &out, "help", GRIDPICO_OK);
    assert(strstr(out.bytes, "Command: inventory --") != NULL);
    assert(strstr(out.bytes, "panic starts the combined Panic action") != NULL);
    assert(strstr(out.bytes, "Tip: append ` -m` to a command for Machine records.") != NULL);
    assert(strstr(out.bytes, "Done.\r\n") != NULL);

    run(&cli, &out, "help panic", GRIDPICO_OK);
    assert(strcmp(out.bytes,
        "panic starts the combined Panic action; panic status reads only the CC123 stage.\r\nDone.\r\n") == 0);
    run(&cli, &out, "help panic -m", GRIDPICO_OK);
    assert(strcmp(out.bytes,
        "COMMAND panic | panic status -- start the combined Panic action or read its CC123 stage\r\nOK\r\n") == 0);

    run(&cli, &out, "inventory", GRIDPICO_OK);
    assert(strstr(out.bytes, "Device: 1 connected unset \"MicroFreak\"\r\n") != NULL);
    assert(strstr(out.bytes, "Port: 1 1 in connected row:1:1 \"MIDI In\"\r\n") != NULL);
    assert(strstr(out.bytes, "Port: 2 1 out connected col:1:1 \"MIDI Out\"\r\n") != NULL);
    assert(strstr(out.bytes, "Done.\r\n") != NULL);
    run(&cli, &out, "inventory -m", GRIDPICO_OK);
    assert(strcmp(out.bytes,
        "DEVICE 1 connected unset \"MicroFreak\"\r\n"
        "PORT 1 1 in connected row:1:1 \"MIDI In\"\r\n"
        "PORT 2 1 out connected col:1:1 \"MIDI Out\"\r\n"
        "OK\r\n") == 0);

    run(&cli, &out, "routing", GRIDPICO_OK);
    assert(strstr(out.bytes, "Routing: 11 -\r\n") != NULL);
    assert(strstr(out.bytes, "MicroFreak") != NULL && strstr(out.bytes, "MIDI In") != NULL &&
           strstr(out.bytes, "MIDI Out") != NULL);
    assert(strstr(out.bytes, "Route: 1 2 MANAGED ACTIVE\r\n") != NULL);
    run(&cli, &out, "route 1 2 managed", GRIDPICO_OK);
    assert(strcmp(out.bytes, "Route: 1 2 MANAGED ACTIVE\r\nDone.\r\n") == 0);
    run(&cli, &out, "route 1 2 managed -m", GRIDPICO_OK);
    assert(strcmp(out.bytes, "ROUTE 1 2 MANAGED ACTIVE\r\nOK\r\n") == 0);
    run(&cli, &out, "route 1 2 managed off if 11 -m", GRIDPICO_OK);
    assert(state.route_writes == 1);
    assert(strcmp(out.bytes, "ROUTE 1 2 MANAGED OFF\r\nOK\r\n") == 0);
    run(&cli, &out, "route 1 2 managed on if 11 -m", GRIDPICO_UNAVAILABLE);
    assert(state.route_writes == 1);
    assert(strcmp(out.bytes, "ERR UNAVAILABLE\r\n") == 0);

    run(&cli, &out, "status", GRIDPICO_OK);
    assert(strcmp(out.bytes, "Status: 7 1 2 0 0\r\nDone.\r\n") == 0);
    const size_t reads = state.snapshot_reads;
    run(&cli, &out, "status -m", GRIDPICO_OK);
    assert(strcmp(out.bytes, "STATUS 7 1 2 0 0\r\nOK\r\n") == 0);
    assert(state.snapshot_reads == reads + 1);
    run(&cli, &out, "status", GRIDPICO_OK);
    assert(strcmp(out.bytes, "Status: 7 1 2 0 0\r\nDone.\r\n") == 0);
    run(&cli, &out, "status -m extra", GRIDPICO_INVALID);
    assert(strcmp(out.bytes, "Invalid command or arguments.\r\n") == 0);
    assert(state.snapshot_reads == reads + 2);

    run(&cli, &out, "panic", GRIDPICO_OK);
    assert(state.panic_applies == 1);
    assert(strcmp(out.bytes, "OK\r\n") == 0);
    run(&cli, &out, "panic -m", GRIDPICO_OK);
    assert(state.panic_applies == 2);
    assert(strcmp(out.bytes, "OK\r\n") == 0);
    run(&cli, &out, "panic status", GRIDPICO_OK);
    assert(state.panic_reads == 1);
    assert(strcmp(out.bytes,
        "Panic stage: CC123 RUNNING 1\r\n"
        "Panic output: 3 9 16 7 PENDING\r\n"
        "Done.\r\n") == 0);
    run(&cli, &out, "panic status -m", GRIDPICO_OK);
    assert(state.panic_reads == 2);
    assert(strcmp(out.bytes,
        "PANIC_STAGE CC123 RUNNING 1\r\n"
        "PANIC_OUT 3 9 16 7 PENDING\r\nOK\r\n") == 0);
    state.panic.state = GRIDPICO_PANIC_STAGE_COMPLETE;
    state.panic.count = GRIDPICO_PATCH_MAX_PORTS;
    for (size_t i = 0; i < state.panic.count; ++i) {
        state.panic.outputs[i] = (gridpico_panic_output){
            .output = {.endpoint = (gridpico_port_id)(i + 1), .generation = 9},
            .requested_count = 16, .state = GRIDPICO_PANIC_OUTPUT_UNCONFIRMED};
    }
    run(&cli, &out, "panic status", GRIDPICO_OK);
    size_t human_rows = 0;
    for (size_t i = 0; i + sizeof("Panic output:") - 1 <= out.size; ++i)
        if (memcmp(out.bytes + i, "Panic output:", sizeof("Panic output:") - 1) == 0)
            ++human_rows;
    assert(human_rows == GRIDPICO_PATCH_MAX_PORTS);
    assert(strstr(out.bytes, "Panic stage: CC123 COMPLETE") == out.bytes);
    assert(out.size < sizeof out.bytes && strstr(out.bytes, "Done.\r\n") != NULL);
    state.panic.state = GRIDPICO_PANIC_STAGE_RUNNING;
    state.panic.count = 1;
    state.panic.outputs[0] = (gridpico_panic_output){
        .output = {.endpoint = 3, .generation = 9}, .requested_count = 16,
        .accepted_count = 7, .state = GRIDPICO_PANIC_OUTPUT_PENDING};
    state.apply_result = GRIDPICO_UNAVAILABLE;
    run(&cli, &out, "panic", GRIDPICO_UNAVAILABLE);
    assert(state.panic_applies == 3);
    assert(strcmp(out.bytes, "ERR UNAVAILABLE\r\n") == 0);

    gridpico_cli_frontend unbound = {0};
    unbound.session_context = &state;
    unbound.read_snapshot = read_snapshot;
    unbound.read_device_color = read_color;
    run(&unbound, &out, "panic", GRIDPICO_UNAVAILABLE);
    assert(strcmp(out.bytes, "ERR UNAVAILABLE\r\n") == 0);
    run(&unbound, &out, "help", GRIDPICO_OK);
    assert(strstr(out.bytes, "panic") == NULL);

    state.apply_result = GRIDPICO_OK;
    state.routing.revision = 11;
    state.routing.graph.route_count = 1;
    state.routing.graph.routes[0].state = GRIDPICO_PATCH_ROUTE_ACTIVE;
    state.route_status = (gridpico_local_route_status){
        .revision = 11, .state = GRIDPICO_PATCH_ROUTE_ACTIVE};
    gridpico_cli_frontend cdc_cli = {0};
    cdc_cli.session_context = &state;
    cdc_cli.read_snapshot = read_snapshot;
    cdc_cli.read_device_color = read_color;
    gridpico_cli_bind_routing(&cdc_cli, &state, read_routing, read_route, set_route,
                              &state.routing);
    gridpico_cli_bind_musical_control(&cdc_cli, &state, NULL, NULL, read_panic,
                                      apply_panic, &state.panic);
    state.panic.state = GRIDPICO_PANIC_STAGE_COMPLETE;
    state.panic.count = GRIDPICO_PATCH_MAX_PORTS;
    for (size_t i = 0; i < state.panic.count; ++i) {
        state.panic.outputs[i] = (gridpico_panic_output){
            .output = {.endpoint = (gridpico_port_id)(i + 1), .generation = 9},
            .requested_count = 16, .state = GRIDPICO_PANIC_OUTPUT_UNCONFIRMED};
    }
    cdc_run(&cdc_cli, &out, "panic status");
    assert(out.size < GRIDPICO_CDC_REPLY_BYTES);
    human_rows = 0;
    for (size_t i = 0; i + sizeof("Panic output:") - 1 <= out.size; ++i)
        if (memcmp(out.bytes + i, "Panic output:", sizeof("Panic output:") - 1) == 0)
            ++human_rows;
    assert(human_rows == GRIDPICO_PATCH_MAX_PORTS);
    assert(strstr(out.bytes, "Done.\r\n") != NULL);
    state.panic.state = GRIDPICO_PANIC_STAGE_RUNNING;
    state.panic.count = 1;
    state.panic.outputs[0] = (gridpico_panic_output){
        .output = {.endpoint = 3, .generation = 9}, .requested_count = 16,
        .accepted_count = 7, .state = GRIDPICO_PANIC_OUTPUT_PENDING};
    cdc_run(&cdc_cli, &out, "routing");
    assert(strstr(out.bytes, "Routing: 11 -\r\n") != NULL);
    assert(strstr(out.bytes, "MIDI In") != NULL && strstr(out.bytes, "MIDI Out") != NULL);
    cdc_run(&cdc_cli, &out, "route 1 2 managed -m");
    assert(strcmp(out.bytes, "ROUTE 1 2 MANAGED ACTIVE\r\nOK\r\n") == 0);
    cdc_run(&cdc_cli, &out, "status");
    assert(strcmp(out.bytes, "Status: 7 1 2 0 0\r\nDone.\r\n") == 0);
    cdc_run(&cdc_cli, &out, "status -m");
    assert(strcmp(out.bytes, "STATUS 7 1 2 0 0\r\nOK\r\n") == 0);
    cdc_run(&cdc_cli, &out, "panic");
    assert(strcmp(out.bytes, "OK\r\n") == 0);
    cdc_run(&cdc_cli, &out, "panic status");
    assert(strcmp(out.bytes,
        "Panic stage: CC123 RUNNING 1\r\n"
        "Panic output: 3 9 16 7 PENDING\r\n"
        "Done.\r\n") == 0);
    puts("J351 human/Machine/CC123 host checks PASS");
    return 0;
}
