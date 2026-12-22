#pragma once

#include <cmath>

struct TouchPosition {
	int x, y;
	bool operator==(const TouchPosition&) const = default;
};

struct TouchCalibration {
	float affine[6]{};

	bool valid() const {
		for (float value : affine) {
			if (!std::isfinite(value)) return false;
		}
		const float determinant = affine[0] * affine[4] - affine[1] * affine[3];
		return determinant > 0.1f && determinant < 25 &&
			affine[0] > 0.25f && affine[0] < 5 && affine[4] > 0.25f && affine[4] < 5 &&
			std::abs(affine[1]) < 1 && std::abs(affine[3]) < 1 &&
			std::abs(affine[2]) < 234 && std::abs(affine[5]) < 234;
	}

	TouchPosition position(TouchPosition raw) const {
		return {
			static_cast<int>(affine[0] * raw.x + affine[1] * raw.y + affine[2]),
			static_cast<int>(affine[3] * raw.x + affine[4] * raw.y + affine[5])
		};
	}

	bool fit(const TouchPosition (&raw)[4], const TouchPosition (&target)[4]) {
		float rawX = 0, rawY = 0, targetX = 0, targetY = 0;
		for (int i = 0; i < 4; ++i) {
			rawX += raw[i].x * 0.25f;
			rawY += raw[i].y * 0.25f;
			targetX += target[i].x * 0.25f;
			targetY += target[i].y * 0.25f;
		}

		// solve the centered least squares fit for both screen axes
		float xx = 0, xy = 0, yy = 0;
		float xToX = 0, yToX = 0, xToY = 0, yToY = 0;
		for (int i = 0; i < 4; ++i) {
			const float x = raw[i].x - rawX, y = raw[i].y - rawY;
			xx += x * x;
			xy += x * y;
			yy += y * y;
			xToX += x * (target[i].x - targetX);
			yToX += y * (target[i].x - targetX);
			xToY += x * (target[i].y - targetY);
			yToY += y * (target[i].y - targetY);
		}
		const float determinant = xx * yy - xy * xy;
		if (determinant < 1) return false;
		affine[0] = (yy * xToX - xy * yToX) / determinant;
		affine[1] = (xx * yToX - xy * xToX) / determinant;
		affine[2] = targetX - affine[0] * rawX - affine[1] * rawY;
		affine[3] = (yy * xToY - xy * yToY) / determinant;
		affine[4] = (xx * yToY - xy * xToY) / determinant;
		affine[5] = targetY - affine[3] * rawX - affine[4] * rawY;
		if (!valid()) return false;
		for (int i = 0; i < 4; ++i) {
			const auto mapped = position(raw[i]);
			if (std::abs(mapped.x - target[i].x) > 18 || std::abs(mapped.y - target[i].y) > 18) return false;
		}
		return true;
	}
};
