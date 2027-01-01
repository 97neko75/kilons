/* Target-side libdbus client and dbus-daemon integration check. */
#include <dbus/dbus.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int main(void) {
    char path[100], address[120], option[130];
    snprintf(path,sizeof path,"/tmp/native-dbus-%ld",(long)getpid());
    snprintf(address,sizeof address,"unix:path=%s",path);
    snprintf(option,sizeof option,"--address=%s",address);
    pid_t daemon=fork();
    if(daemon==0) {
        execl("/bin/dbus-daemon","dbus-daemon","--nofork","--nopidfile",
              "--config-file=/usr/share/kilons/dbus-test.conf",option,(char *)NULL);
        _exit(127);
    }
    if(daemon<0){perror("fork");return 1;}
    DBusConnection *connection=NULL;
    DBusError error;dbus_error_init(&error);
    for(unsigned i=0;i<500;i++) {
        connection=dbus_connection_open_private(address,&error);
        if(connection)break;
        dbus_error_free(&error);
        int status;
        if(waitpid(daemon,&status,WNOHANG)==daemon){daemon=-1;break;}
        struct timespec delay={0,10000000};nanosleep(&delay,NULL);
    }
    int rc=1;
    if(connection) {
        dbus_connection_set_exit_on_disconnect(connection,FALSE);
        if(dbus_bus_register(connection,&error)) {
            const char *name=dbus_bus_get_unique_name(connection);
            DBusMessage *call=dbus_message_new_method_call(DBUS_SERVICE_DBUS,
                DBUS_PATH_DBUS,DBUS_INTERFACE_DBUS,"GetId");
            DBusMessage *reply=call?dbus_connection_send_with_reply_and_block(connection,call,5000,&error):NULL;
            const char *id=NULL;
            if(name && name[0]==':' && reply &&
               dbus_message_get_args(reply,&error,DBUS_TYPE_STRING,&id,DBUS_TYPE_INVALID) &&
               id && strlen(id)==32)rc=0;
            if(reply)dbus_message_unref(reply);
            if(call)dbus_message_unref(call);
        }
        dbus_connection_close(connection);
        dbus_connection_unref(connection);
    }
    if(dbus_error_is_set(&error))fprintf(stderr,"native-dbus-check: %s: %s\n",error.name,error.message);
    dbus_error_free(&error);
    if(daemon>0){kill(daemon,SIGTERM);while(waitpid(daemon,NULL,0)<0 && errno==EINTR){}}
    unlink(path);
    puts(rc?"native-dbus-check: FAIL":"native-dbus-check: upstream daemon, authentication and GetId PASS");
    return rc;
}
