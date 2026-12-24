Please report security issues to nicholas.marriott@gmail.com.

A security issue must be reachable using untrusted input, such as escape
sequences received from a program running inside tmux.

Any user who can access the tmux socket is trusted by definition; if the
ownership or permissions on a socket must be changed in order for another user
to trigger the problem, it is not a security issue. Please report these as
ordinary bugs.
