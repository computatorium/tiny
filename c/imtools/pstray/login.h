#ifndef PSTRAY_LOGIN_H
#define PSTRAY_LOGIN_H

typedef enum { LOGIN_OFF, LOGIN_ON, LOGIN_CONFLICT, LOGIN_ERROR } LoginState;
typedef enum { LOGIN_STATUS, LOGIN_ENABLE, LOGIN_DISABLE } LoginRequest;

LoginState login_registration(LoginRequest request);

#endif
