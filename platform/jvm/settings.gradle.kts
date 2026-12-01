pluginManagement {
    repositories {
        // The JVM Kotlin plugin marker, implementation and BOM are all on
        // Maven Central. Avoid the redundant Plugin Portal redirect path.
        mavenCentral()
    }
}

dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        mavenCentral()
    }
}

rootProject.name = "nuvio-engine-jvm"
