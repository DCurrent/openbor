/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey - 2026-12-03
 * Deferred presentation changes retain the module's authored resolution.
 */
#ifndef OPENBOR_VIDEO_PROJECTION_H
#define OPENBOR_VIDEO_PROJECTION_H

#define VIDEO_PROJECTION_AUTOMATIC 0

typedef enum e_video_projection_property
{
    VIDEO_PROJECTION_PROPERTY_SCALE,
    VIDEO_PROJECTION_PROPERTY_STATUS
} e_video_projection_property;

typedef enum e_video_projection_status
{
    VIDEO_PROJECTION_STATUS_IDLE,
    VIDEO_PROJECTION_STATUS_PENDING,
    VIDEO_PROJECTION_STATUS_APPLIED,
    VIDEO_PROJECTION_STATUS_FAILED
} e_video_projection_status;

/* Zero selects desktop fullscreen or Android Automatic. Positive finite
 * values from 0.25 through 8 select a desktop window or Android scene scale.
 * Acceptance queues one atomic request; a newer accepted request replaces it.
 * Invalid requests leave the pending request and applied settings untouched.
 */
int video_projection_request(double scale);
double video_projection_scale(void);
e_video_projection_status video_projection_status(void);

/* Only call between outer updates, before profiling, input or scene drawing.
 * Failed application restores the old settings and recreates the old mode.
 * Zero means that recovery also failed and presentation cannot continue.
 */
int video_projection_apply(void);
void video_projection_reset(void);

#endif
