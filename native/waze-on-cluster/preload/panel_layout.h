// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WOC_PANEL_LAYOUT_H
#define WOC_PANEL_LAYOUT_H

/* iDrive 7, IC_MID. All coordinates are in the phone's 1920x720
 * picture. Keep the centre free between dashboard.js's instrument boxes
 * (x 532..1388), below the camera and above the bottom band (y 624).
 * test_panel_geometry.js checks these against the actual dashboard. */
#define PANEL_DASH_X 552
#define PANEL_DASH_Y 152
#define PANEL_DASH_W 816
#define PANEL_DASH_H 456

/* MapFeed centres the largest local turn card at y 176..254. */
#define PANEL_CARD_X 552
#define PANEL_CARD_Y 272
#define PANEL_CARD_W 816
#define PANEL_CARD_H 336

/* A compact local card sits at y 560..608. Keep the route above it. */
#define PANEL_BOTTOM_X 552
#define PANEL_BOTTOM_Y 152
#define PANEL_BOTTOM_W 816
#define PANEL_BOTTOM_H 392

/* The phone draws the directions inside this area on its full page. */
#define PANEL_PHONE_X 560
#define PANEL_PHONE_Y 160
#define PANEL_PHONE_W 800
#define PANEL_PHONE_H 448

#endif
