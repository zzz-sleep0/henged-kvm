/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_FORCE_H
#define HOSTED_FORCE_H

/*
 * Loader-side forced lifecycle actions.  They are distinct from the guest's
 * cooperative terminal calls so the resulting status can name the action.
 */
enum hosted_force_reason {
	HOSTED_FORCE_NONE = 0,
	HOSTED_FORCE_STOP,
	HOSTED_FORCE_RESET,
	HOSTED_FORCE_REVOKE,
};

#endif /* HOSTED_FORCE_H */
