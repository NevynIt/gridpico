/* All operations below belong to the serialized router foreground. */
static bool pico_panic_cdc_current(void)
{
    return panic_cdc_generation != 0 && panic_cdc_generation != UINT32_MAX &&
        native_bus_epoch != 0 && native_bus_epoch != UINT32_MAX &&
        native_bus_epoch == native_accepted_reset_epoch && native_bus_epoch == native_mounted_epoch && tud_mounted() &&
        command.dtr && tud_cdc_connected() && !router.keys_mode && !router.keys_cutover;
}

static bool same_panic_panel(const pico_panic_panel_owner *a, const pico_panic_panel_owner *b)
{
    return a->port == b->port && a->frontend_generation == b->frontend_generation &&
        a->input_generation == b->input_generation && a->lifetime == b->lifetime &&
        a->index == b->index && a->peer == b->peer && a->cable == b->cable &&
        a->address == b->address && a->interface_number == b->interface_number && a->endpoint == b->endpoint;
}

static void settle_pico_panic_turn(void)
{
    if (pico_panic.report.state == GRIDPICO_PANIC_STAGE_RUNNING) return;
#ifdef GRIDPICO_RP2040_BENCH_TRACE
    if (router.panic_suspended) panic_terminal_us = time_us_64();
#endif
    router.panic_suspended = false;
}

static void cancel_pico_panic(void)
{
    gridpico_pico_panic_cancel(&pico_panic);
    settle_pico_panic_turn();
}

static void check_pico_panic_owner(void)
{
    if (pico_panic.report.state != GRIDPICO_PANIC_STAGE_RUNNING) return;
    if (pico_panic_owner.kind == PICO_PANIC_OWNER_CDC &&
        pico_panic_cdc_current() && pico_panic.caller == panic_cdc_generation &&
        pico_panic.bus_epoch == native_bus_epoch) return;
    if (pico_panic_owner.kind == PICO_PANIC_OWNER_PANEL && physical_panic_mode()) {
        pico_panic_panel_owner current;
        if (read_panic_panel_owner(&current) && same_panic_panel(&pico_panic_owner.panel, &current)) return;
    }
    cancel_pico_panic();
}

static bool resolve_pico_panic(gridpico_port_id id, gridpico_pico_panic_path *out)
{
    const gridpico_patch_graph *graph = &router.graph;
    const gridpico_patch_inventory *inv = &graph->inventory;
    for (size_t i = 0; i < inv->port_count; ++i) {
        const gridpico_patch_port *port = &inv->ports[i];
        if (port->id != id) continue;
        if (port->direction != GRIDPICO_PATCH_OUTPUT || port->state != GRIDPICO_PATCH_CONNECTED ||
            !port->patch_eligible || graph->port_capabilities[i] != GRIDPICO_LOCAL_PORT_MANAGED ||
            graph->ports[i].apc_led_reserved || graph->ports[i].apc_panel_reserved ||
            graph->ports[i].generation == 0) return false;
        const gridpico_connection output = {id, graph->ports[i].generation};
        if (id == graph->native_virtual_cable.destination) {
            if (!native_epoch_current() || tud_suspended() || !router.native_output_ready ||
                router.native_output_backpressured ||
                !router.attached[GRIDPICO_PICO_WEB] ||
                output.generation != router.generation[GRIDPICO_PICO_WEB]) return false;
            *out = (gridpico_pico_panic_path){
                .output = output, .lifetime = native_active_epoch, .configuration = native_active_configuration,
                .index = GRIDPICO_PICO_PANIC_NATIVE, .endpoint = GRIDPICO_NATIVE_MIDI_IN_EP, .peer = GRIDPICO_PICO_WEB,
                /* Keep the direct batch short on the installed 64-byte EP83. */
                .batch_events = GRIDPICO_PICO_PANIC_NATIVE_BATCH,
            };
            return true;
        }
        usb_midi_lane lane;
        if (lookup_lane(id, true, &lane) != GRIDPICO_OK || !observations[lane.index].verified ||
            output.generation != router.generation[lane.peer]) return false;
        const host_interface *itf = &interfaces[lane.index];
        const uint8_t endpoint = host_endpoints_out[lane.index];
        if (lane.cable >= itf->tx_cables || endpoint == 0 || tu_edpt_dir(endpoint) != TUSB_DIR_OUT) return false;
        *out = (gridpico_pico_panic_path){
            .output = output, .lifetime = observations[lane.index].lifetime, .index = lane.index,
            .address = itf->device_address, .interface_number = itf->number, .endpoint = endpoint,
            .cable = lane.cable, .peer = (uint8_t)lane.peer,
            .batch_events = observations[lane.index].panic_batch_events,
        };
        return true;
    }
    return false;
}

static gridpico_result read_pico_panic(void *context, gridpico_panic_stage_report *out)
{
    if (!pico_panic_cdc_current()) return GRIDPICO_UNAVAILABLE;
    const gridpico_pico_panic *panic = context;
    gridpico_pico_panic_cc123_report(panic, out);
    return GRIDPICO_OK;
}

static void suspend_ordinary_for_panic(void)
{
#ifdef GRIDPICO_RP2040_BENCH_TRACE
    panic_accepted_us = time_us_64();
    panic_terminal_us = pico_panic.report.state == GRIDPICO_PANIC_STAGE_RUNNING ? 0 : panic_accepted_us;
#endif
    uint32_t issued_peers = 0;
    if (native_out.kind == NATIVE_OUT_NOTE && native_epoch_current() &&
        native_out.generation == router.generation[GRIDPICO_PICO_WEB]) {
        const gridpico_pico_packet *head = gridpico_pico_router_note(&router, GRIDPICO_PICO_WEB);
        if (head != NULL && memcmp(head->bytes, native_out.packet.bytes, sizeof head->bytes) == 0)
            issued_peers |= UINT32_C(1) << GRIDPICO_PICO_WEB;
    }
    for (uint8_t index = 0; index < CFG_TUH_MIDI; ++index) {
        const host_interface *itf = &interfaces[index];
        if (itf->busy && !itf->faulted && itf->panic_ticket.job == 0 &&
            itf->out_lifetime == observations[index].lifetime && current_musical_flight(index))
            issued_peers |= UINT32_C(1) << itf->out_owner;
    }
    gridpico_pico_router_panic_suspend(&router, issued_peers);
    router.panic_suspended = pico_panic.report.state == GRIDPICO_PANIC_STAGE_RUNNING;
}

static gridpico_result start_pico_panic(void *context, gridpico_panic_stage_report *out)
{
    check_pico_panic_owner();
    if (!pico_panic_cdc_current()) return GRIDPICO_UNAVAILABLE;
    const gridpico_result result = gridpico_pico_panic_start(context, panic_cdc_generation, native_bus_epoch,
                                                           &router.graph.inventory, resolve_pico_panic, out);
    if (result == GRIDPICO_OK) {
        pico_panic_owner.kind = PICO_PANIC_OWNER_CDC;
        suspend_ordinary_for_panic();
    }
    return result;
}

static gridpico_result start_physical_panic(void *panel_context)
{
    if (panel_context != &router.panels[GRIDPICO_PICO_APC] || !physical_panic_admitted()) return GRIDPICO_UNAVAILABLE;
    check_pico_panic_owner();
    pico_panic_panel_owner panel;
    if (!read_panic_panel_owner(&panel)) return GRIDPICO_UNAVAILABLE;
    const gridpico_result result = gridpico_pico_panic_start(
        &pico_panic, panel.frontend_generation, panel.lifetime, &router.graph.inventory, resolve_pico_panic, &panic_reply);
    if (result == GRIDPICO_OK) {
        pico_panic_owner.panel = panel;
        pico_panic_owner.kind = PICO_PANIC_OWNER_PANEL;
        suspend_ordinary_for_panic();
    }
    return result;
}

static void finish_pico_panic(gridpico_pico_panic_ticket ticket, bool exact)
{
    check_pico_panic_owner();
    gridpico_pico_panic_complete(&pico_panic, ticket, exact);
    settle_pico_panic_turn();
}

static bool native_panic_ready(void)
{
    const uint32_t irq = save_and_disable_interrupts();
    const bool ready = native_epoch_current() && native_out.kind == NATIVE_OUT_IDLE && !tud_suspended() &&
        (native_out_started || !tud_task_event_ready()) && native_endpoint_quiet() &&
        usbd_edpt_ready(DEVICE_ROOT, GRIDPICO_NATIVE_MIDI_IN_EP);
    restore_interrupts(irq);
    return ready;
}

static bool host_panic_ready(const gridpico_pico_panic_path *path)
{
    const host_interface *itf = &interfaces[path->index];
    return !itf->panic_yield &&
        host_out_current(path->index, (gridpico_pico_peer)path->peer, path->cable) &&
        !usbh_edpt_busy(path->address, path->endpoint);
}

static gridpico_pico_panic_submit submit_pico_panic(const gridpico_pico_panic_path *path,
    gridpico_pico_panic_ticket ticket)
{
    const uint16_t length = ticket.count * GRIDPICO_PICO_PACKET_BYTES;
    const gridpico_pico_packet *head;
    if (path->index == GRIDPICO_PICO_PANIC_NATIVE) {
        if (native_out.panic_yield || !native_panic_ready())
            return GRIDPICO_PICO_PANIC_DEFER;
        gridpico_pico_panic_pack(native_out.panic_packets, path->cable, ticket);
        if (!submit_native_transfer((uint8_t *)&native_out.panic_packets, length, NATIVE_OUT_PANIC))
            return native_panic_ready() ? GRIDPICO_PICO_PANIC_REFUSED : GRIDPICO_PICO_PANIC_DEFER;
        native_out.panic_ticket = ticket;
        head = native_out.panic_packets;
    } else {
        if (!host_panic_ready(path)) return GRIDPICO_PICO_PANIC_DEFER;
        host_interface *itf = &interfaces[path->index];
        gridpico_pico_panic_pack(itf->panic_packets, path->cable, ticket);
        itf->in_flight = itf->panic_packets[0];
        if (!submit_host_transfer(path->index, (gridpico_pico_peer)path->peer, (uint8_t *)&itf->panic_packets, length))
            return host_panic_ready(path) ? GRIDPICO_PICO_PANIC_REFUSED : GRIDPICO_PICO_PANIC_DEFER;
        itf->panic_ticket = ticket;
        head = itf->panic_packets;
    }
    add_trace('G', path->peer, head->bytes, sizeof head->bytes);
    return GRIDPICO_PICO_PANIC_ISSUED;
}

static void service_pico_panic(void)
{
    if (pico_panic.report.state != GRIDPICO_PANIC_STAGE_RUNNING) return;
    check_pico_panic_owner();
    gridpico_pico_panic_service(&pico_panic, resolve_pico_panic, submit_pico_panic);
    settle_pico_panic_turn();
    /* The ordinary host and native foreground services run next. Give them
     * a ready endpoint turn for LED work even when this pass was delayed. */
    for (uint8_t index = 0; index < CFG_TUH_MIDI; ++index) {
        host_interface *itf = &interfaces[index];
        if (itf->panic_yield && !usbh_edpt_busy(itf->device_address, host_endpoints_out[index]))
            itf->panic_yield = false;
    }
    native_out.panic_yield = false;
}
