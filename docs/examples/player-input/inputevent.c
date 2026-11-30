/*
 * Damon V. Caskey
 * 2026-11-30
 * Example ordinary event hook. Only admitted events arrive here. Committed
 * text and editing keys retain their order; the creator owns the text field.
 */
void main()
{
    void event = getlocalvar("event");
    int type = get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_TYPE"));

    if(type == openborconstant("INPUT_EVENT_TEXT_INPUT"))
        log("Text: " + get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_TEXT")) + "\n");

    if(type == openborconstant("INPUT_EVENT_KEY_PRESS") || type == openborconstant("INPUT_EVENT_KEY_REPEAT"))
    {
        int key = get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_CODE"));
        if(key == openborconstant("INPUT_KEY_BACKSPACE") || key == openborconstant("INPUT_KEY_DELETE") || key == openborconstant("INPUT_KEY_RETURN"))
            log("Editing key: " + key + "\n");
    }

    if(type == openborconstant("INPUT_EVENT_MOUSE_BUTTON_PRESS"))
        log("Mouse button at "
            + get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_X")) + ", "
            + get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_Y")) + "\n");

    if(type == openborconstant("INPUT_EVENT_MOUSE_WHEEL"))
        log("Wheel: " + get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_DX"))
            + ", " + get_input_event_property(event, openborconstant("INPUT_EVENT_PROPERTY_DY")) + "\n");
}
