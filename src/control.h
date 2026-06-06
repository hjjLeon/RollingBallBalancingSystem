#pragma once

// 逆运动学：板倾角 (alpha_x, alpha_y) [rad] → 3 个舵机角度 [度]
void control_inverse_kinematics(double alpha_x, double alpha_y, double angles_deg[3]);
