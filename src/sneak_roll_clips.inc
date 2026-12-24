		constexpr float kWayFront[]{
			0.0f, 3.55f, 7.31f, 11.28f, 15.51f, 20.06f, 24.94f, 30.08f, 35.4f, 40.86f, 46.45f, 52.1f, 57.78f, 63.46f, 69.16f,
			74.86f, 80.54f, 86.18f, 91.73f, 97.17f, 102.5f, 107.69f, 112.71f, 117.56f, 122.24f, 126.73f, 131.04f, 135.2f, 139.22f, 143.12f,
			146.91f, 150.59f, 154.18f, 157.67f, 161.03f, 164.2f, 167.18f, 169.93f, 172.44f, 174.7f, 176.69f, 178.41f, 179.85f, 181.02f, 181.96f,
			182.66f, 183.17f, 183.51f, 183.74f, 183.86f, 183.91f, 183.93f, 183.94f, 183.95f, 183.95f
		};
		constexpr float kWayLeft[]{
			0.0f, 3.2f, 6.48f, 9.85f, 13.35f, 17.03f, 20.93f, 25.08f, 29.49f, 34.19f, 39.17f, 44.37f, 49.7f, 55.14f, 60.66f,
			66.23f, 71.82f, 77.4f, 82.98f, 88.57f, 94.14f, 99.65f, 105.06f, 110.35f, 115.5f, 120.49f, 125.3f, 129.95f, 134.46f, 138.82f,
			143.05f, 147.16f, 151.18f, 155.1f, 158.9f, 162.57f, 166.07f, 169.38f, 172.45f, 175.25f, 177.78f, 180.02f, 181.98f, 183.67f, 185.1f,
			186.3f, 187.29f, 188.1f, 188.73f, 189.22f, 189.57f, 189.81f, 189.95f, 190.02f, 190.03f, 190.03f, 190.03f, 190.03f, 190.03f
		};
		constexpr RollClip kRolls[]{
			{ "Animations\\VPC\\Dodge\\sneakroll_front.hkx", "Animations\\VPC\\Dodge\\sneakroll_front_b.hkx", "front", 0.9000f, 0.0f, 0, kWayFront,
				{ { { 0.0f, 0.205f }, { 0.55f, 9.0f } }, { { 0.0f, 0.03f }, { 0.59f, 9.0f } } }, { 2, 2 } },
			{ "Animations\\VPC\\Dodge\\sneakroll_left.hkx", "Animations\\VPC\\Dodge\\sneakroll_left_b.hkx", "left", 0.9667f, -90.0f * kDeg, 0, kWayLeft,
				{ { { 0.0f, 0.015f }, { 0.135f, 0.245f }, { 0.59f, 9.0f } }, { { 0.0f, 0.15f }, { 0.6f, 0.67f }, { 0.86f, 9.0f } } }, { 3, 3 } },
			{ "Animations\\VPC\\Dodge\\sneakroll_right.hkx", "Animations\\VPC\\Dodge\\sneakroll_right_b.hkx", "right", 0.9000f, 90.0f * kDeg, 1, kWayFront,
				{ { { 0.0f, 0.03f }, { 0.59f, 9.0f } }, { { 0.0f, 0.205f }, { 0.55f, 9.0f } } }, { 2, 2 } },
		};
