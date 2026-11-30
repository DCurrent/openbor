/*
 * Damon V. Caskey
 * 2026-11-30
 * Example interception hook. F8 toggles text entry for player 1. Holding
 * controller input 0 and pressing input 1 toggles controller processing.
 * The early hook remains reachable while ordinary processing is disabled.
 */
void main()
{
    void input = getlocalvar("input");
    void event = getlocalvar("event");
    int type = get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_TYPE"));
    int code = get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_CODE"));
    int flags = get_player_input_property(input, openborconstant("PLAYER_INPUT_PROPERTY_PROCESSING"));

    if(type == openborconstant("INPUT_EVENT_KEY_PRESS") && code == openborconstant("INPUT_KEY_F8"))
    {
        int typing = !get_player_input_property(input, openborconstant("PLAYER_INPUT_PROPERTY_TEXT_ENABLED"));

        flags = flags | openborconstant("INPUT_PROCESS_KEYBOARD_EVENTS") | openborconstant("INPUT_PROCESS_MOUSE");
        if(typing)
            flags = flags & ~openborconstant("INPUT_PROCESS_KEYBOARD_BINDINGS");
        else
            flags = flags | openborconstant("INPUT_PROCESS_KEYBOARD_BINDINGS");

        set_player_input_property(input, openborconstant("PLAYER_INPUT_PROPERTY_PROCESSING"), flags);
        set_player_input_property(input, openborconstant("PLAYER_INPUT_PROPERTY_TEXT_ENABLED"), typing);
        set_player_input_property(input, openborconstant("PLAYER_INPUT_PROPERTY_CURSOR_VISIBLE"), typing);
        set_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_HANDLED"), 1);
        log("Input example: text mode = " + typing + "\n");
    }

    if(type == openborconstant("INPUT_EVENT_CONTROLLER_PRESS") && code == 1)
    {
        int device = get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_DEVICE_INDEX"));
        if(get_input_controller_state(input, device, 0, openborconstant("INPUT_STATE_HELD"), 1))
        {
            if(flags & openborconstant("INPUT_PROCESS_CONTROLLER"))
                flags = flags & ~openborconstant("INPUT_PROCESS_CONTROLLER");
            else
                flags = flags | openborconstant("INPUT_PROCESS_CONTROLLER");

            set_player_input_property(input, openborconstant("PLAYER_INPUT_PROPERTY_PROCESSING"), flags);
            set_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_HANDLED"), 1);
            log("Input example: controller processing = "
                + ((flags & openborconstant("INPUT_PROCESS_CONTROLLER")) != 0) + "\n");
        }
    }
}
