// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "MiraAskpass",
    platforms: [
        .macOS(.v13),
    ],
    products: [
        .library(name: "MiraAskpassKit", targets: ["MiraAskpassKit"]),
        .executable(name: "MiraAskpass", targets: ["MiraAskpass"]),
    ],
    targets: [
        .target(
            name: "MiraAskpassKit",
            path: "Sources/MiraAskpassKit"
        ),
        .executableTarget(
            name: "MiraAskpass",
            dependencies: ["MiraAskpassKit"],
            path: "Sources/MiraAskpass"
        ),
        .testTarget(
            name: "MiraAskpassKitTests",
            dependencies: ["MiraAskpassKit"],
            path: "Tests/MiraAskpassKitTests"
        ),
    ]
)
