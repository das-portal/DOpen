/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main dopen_main
#include "../src/main.c"
#undef main

int main(void)
{
    gtk_init();
    DOpenConfig *c=dopen_config_new();
    g_autoptr(GError) error=NULL;
    g_assert_true(compat_validate_keys(c,&error));
    g_assert_cmpstr(c->keys[dopen_command_index("move")],==,"<Control><Shift>m");
    g_assert_cmpstr(c->keys[dopen_command_index("datestamp")],==,"<Control>d");
    g_assert_cmpstr(c->keys[dopen_command_index("iconinfo")],==,"<Control>i");
    g_autofree char *data=dopen_config_serialize(c,NULL);
    DOpenConfig *copy=dopen_config_parse(data,-1,&error);
    g_assert_nonnull(copy);g_assert_cmpuint(copy->banks->len,==,c->banks->len);
    DOpenBank *first=g_ptr_array_index(copy->banks,0);
    DOpenButton *button=g_ptr_array_index(first->buttons,0);
    g_assert_cmpstr(button->primary,==,"copy");
    g_assert_cmpstr(button->secondary,==,"copyas");
    gint move=dopen_command_index("move"),copy_index=dopen_command_index("copy");
    g_free(copy->keys[move]);copy->keys[move]=g_strdup(copy->keys[copy_index]);
    g_assert_false(compat_validate_keys(copy,&error));g_clear_error(&error);
    g_free(copy->keys[move]);copy->keys[move]=g_strdup("F6");
    g_assert_true(compat_validate_keys(copy,&error));
    AppState state={.config=copy};
    g_autofree char *hint=action_hint(&state,"move");
    g_assert_nonnull(strstr(hint,"F6"));
    dopen_config_free(copy);dopen_config_free(c);
    g_print("PASS classic shortcuts, collision rejection, custom shortcut hover and bank roundtrip\n");
    return 0;
}
